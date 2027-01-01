/* the packets, the ways to the others, and the clock: what every kind of a5tream shares. see a5net.h */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "a5net.h"
#include "plat.h"

volatile sig_atomic_t stopped;

// ms since some moment
int64_t now_ms( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_MONOTONIC, &t );
  return t.tv_sec * (int64_t)1000 + t.tv_nsec / 1000000;
  }

// a line to the player
void say( const char *form, ... )
  {
  char b[600], t[620];
  va_list ap;
  va_start( ap, form );
  vsnprintf( b, sizeof b, form, ap );
  va_end( ap );
  snprintf( t, sizeof t, "a5tream: %s", b );
  a5show_say( t );
  }

// the input is too loud
void say_clip( const Options *o, const A5Level *l, int64_t now )
  {
  static int64_t said, clips;
  if( o->quiet || a5show_is_on() || l->clips == clips || ( said && now - said < 60000 ) )
    return;
  clips = l->clips;
  said = now;
  say( "CLIP: the input reaches the top. turn it down at the card" );
  }

// how long it has run
void time_words( char *t, size_t n )
  {
  static int64_t begun;
  if( ! begun )
    begun = now_ms();
  int s = (int)( ( now_ms() - begun ) / 1000 );
  snprintf( t, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60 );
  }

// a fault that ends the program
void die( const char *why )
  {
  say( "%s", why );
  exit( 2 );
  }

// wait until a moment, given in ns from a start. a signal ends the wait
void until( const struct timespec *from, int64_t ns )
  {
  struct timespec t = *from;
  t.tv_sec += ns / 1000000000;
  t.tv_nsec += ns % 1000000000;
  if( t.tv_nsec >= 1000000000 )
    {
    t.tv_sec++;
    t.tv_nsec -= 1000000000;
    }
  while( ! stopped && clock_nanosleep( CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL ) == EINTR )
    {
    }
  }

// all of a tick, however many writes it takes. 0 ok
int write_all( const unsigned char *b, size_t n )
  {
  while( n )
    {
    ssize_t w = write( 1, b, n );
    if( w < 0 && errno == EINTR && ! stopped )
      continue;
    if( w <= 0 )
      return -1;
    b += w;
    n -= (size_t)w;
    }
  return 0;
  }

/* ------------------------------------------------------------------ packets */

// an address that is not of the open internet: our own networks, and those of providers who share addresses
static int is_near( const struct sockaddr_in *a )
  {
  uint32_t ip = ntohl( a->sin_addr.s_addr );
  return ip >> 24 == 10 || ip >> 24 == 127 || ip >> 20 == 0xac1 || ip >> 16 == 0xc0a8 || ip >> 16 == 0xa9fe ||
         ip >> 22 == 0x191;
  }

// seal and send. body has room for HEAD in front of it and the proof behind
void net_put( Net *net, const struct sockaddr_in *to, unsigned char *packet, size_t n )
  {
  memcpy( packet, "a5T1", 4 );
  memcpy( packet + 4, net->id, 8 );
  asp_st64( packet + 12, ++net->number );
  a5seal_lock( net->key, net->number, packet, HEAD, packet + HEAD, n, packet + HEAD + n );
  sendto( net->fd, packet, HEAD + n + A5SEAL_TAG, 0, (const struct sockaddr *)to, sizeof *to );
  }

// the place kept for a program's key, worked out the first time it is seen
static int known( Net *net, const unsigned char *id )
  {
  for( int i = 0; i < KNOWN; i++ )
    if( net->known[i].used && ! memcmp( net->known[i].id, id, 8 ) )
      return i;
  return -1;
  }

// the answer of a STUN server: where it saw us (RFC 5389)
static void stun_reply( Net *net, const unsigned char *p, size_t n )
  {
  if( n < 20 || p[0] != 1 || p[1] != 1 || memcmp( p + 8, net->stun_id, 12 ) )
    return;
  for( size_t i = 20; i + 4 <= n; )
    {
    unsigned type = p[i] << 8 | p[i + 1], len = p[i + 2] << 8 | p[i + 3];
    if( type == 0x0020 && len >= 8 && i + 12 <= n && p[i + 5] == 1 )
      {
      struct sockaddr_in a;
      unsigned char b[6];
      static const unsigned char cookie[4] = { 0x21, 0x12, 0xa4, 0x42 };
      for( int k = 0; k < 2; k++ )
        b[k] = p[i + 6 + k] ^ cookie[k];
      for( int k = 0; k < 4; k++ )
        b[2 + k] = p[i + 8 + k] ^ cookie[k];
      memset( &a, 0, sizeof a );
      a.sin_family = AF_INET;
      memcpy( &a.sin_port, b, 2 );
      memcpy( &a.sin_addr, b + 2, 4 );
      if( net->meet )
        a5meet_seen( net->meet, &a );
      return;
      }
    i += 4 + ( ( len + 3 ) & ~3u );
    }
  }

// one good packet: its body is at p + HEAD. returns the body's length, 0 for nothing of use, -1 when there are no more
int net_take( Net *net, unsigned char *p, size_t most, struct sockaddr_in *from )
  {
  socklen_t len = sizeof *from;
  ssize_t n = recvfrom( net->fd, p, most, 0, (struct sockaddr *)from, &len );
  if( n < 0 )
    return errno == EAGAIN || errno == EWOULDBLOCK ? -1 : 0;
  if( n >= 20 && p[4] == 0x21 && p[5] == 0x12 && p[6] == 0xa4 && p[7] == 0x42 )
    {
    stun_reply( net, p, (size_t)n );
    return 0;
    }
  if( net->far && is_near( from ) )
    return 0;
  if( n < HEAD + 1 + A5SEAL_TAG || memcmp( p, "a5T1", 4 ) || ! memcmp( p + 4, net->id, 8 ) )
    return 0;

  int k = known( net, p + 4 ), body = (int)n - HEAD - A5SEAL_TAG;
  unsigned char key[A5SEAL_KEY];
  if( k >= 0 )
    memcpy( key, net->known[k].key, sizeof key );
  else
    a5seal_sub( net->room_key, "packet", p + 4, 8, key );
  uint64_t number = asp_ld64( p + 12 );
  if( a5seal_open( key, number, p, HEAD, p + HEAD, (size_t)body, p + HEAD + body ) )
    return 0;

  // remembered only now that it has proved itself
  if( k < 0 )
    {
    k = net->known_at;
    net->known_at = ( k + 1 ) % KNOWN;
    memcpy( net->known[k].id, p + 4, 8 );
    memcpy( net->known[k].key, key, sizeof key );
    net->known[k].used = 1;
    net->known[k].number = 0;
    }

  // sound may come out of order. anything else that is older than the last is a copy, or no longer true
  if( p[HEAD] != DATA && p[HEAD] < SOUND )
    {
    if( number <= net->known[k].number )
      return 0;
    net->known[k].number = number;
    }
  return body;
  }

// "I am here"
void net_hello( Net *net, const struct sockaddr_in *to, char role, const unsigned char *whom )
  {
  unsigned char p[HEAD + 10 + A5SEAL_TAG];
  if( net->far && is_near( to ) )
    return;
  p[HEAD] = HELLO;
  p[HEAD + 1] = (unsigned char)role;
  if( whom )
    memcpy( p + HEAD + 2, whom, 8 );
  else
    memset( p + HEAD + 2, 0, 8 );
  net_put( net, to, p, 10 );
  }

// open the socket, make the keys, and find out who is about
void net_open( Net *net, Options *o )
  {
  memset( net, 0, sizeof *net );
  net->fd = socket( AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0 );
  int big = 4 << 20;
  setsockopt( net->fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof big );
  setsockopt( net->fd, SOL_SOCKET, SO_SNDBUF, &big, sizeof big );

  struct sockaddr_in a;
  socklen_t n = sizeof a;
  memset( &a, 0, sizeof a );
  a.sin_family = AF_INET;
  a.sin_port = htons( (unsigned short)o->port );
  if( net->fd < 0 || bind( net->fd, (struct sockaddr *)&a, sizeof a ) )
    die( "cannot have that UDP port" );
  getsockname( net->fd, (struct sockaddr *)&a, &n );
  net->port = ntohs( a.sin_port );
  net->far = o->far;

  if( a5seal_random( net->id, 8 ) || a5seal_random( net->stun_id, 12 ) )
    die( "no random numbers" );
  a5seal_room( o->room, o->secret, net->room_key );
  a5seal_sub( net->room_key, "packet", net->id, 8, net->key );

  if( o->peer[0] && a5meet_find( o->peer, &net->peer ) )
    die( "cannot find the address given with --peer" );
  if( o->stun[0] && a5meet_find( o->stun, &net->stun ) )
    say( "cannot find the STUN server: going on without it" );
  if( o->meet[0] )
    {
    char id[17];
    for( int i = 0; i < 8; i++ )
      sprintf( id + 2 * i, "%02x", net->id[i] );
    net->meet = a5meet_open( o->meet, net->room_key, id, o->role, o->name, net->port );
    if( ! net->meet )
      die( "the meeting page must be http://host/path" );
    }

  if( o->ctl )
    {
    int port = 0;
    net->ctl = ctl_open( o->ctl > 1 ? o->ctl : 0, &port );
    if( ! net->ctl )
      die( "cannot have that control port" );
    say( "control port %d", port );

    // for a5control, which looks there
    FILE *f = o->ctl_file[0] ? fopen( o->ctl_file, "w" ) : NULL;
    if( f )
      fprintf( f, "%d %d\n", port, (int)getpid() );
    if( o->ctl_file[0] && ( ! f || fclose( f ) ) )
      say( "cannot write %s: a5control will not find this", o->ctl_file );
    }
  say( "UDP port %d", net->port );
  }

// now and then: the STUN question, and what the meeting page knows
void net_care( Net *net, int64_t now )
  {
  if( net->stun.sin_port && net->meet && now >= net->stun_at )
    {
    unsigned char q[20] = { 0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42 };
    memcpy( q + 8, net->stun_id, 12 );
    sendto( net->fd, q, 20, 0, (struct sockaddr *)&net->stun, sizeof net->stun );
    net->stun_at = now + 20000;
    }
  if( net->meet && now >= net->meet_at )
    {
    net->others = a5meet_peers( net->meet, net->other, A5MEET_PEERS );
    net->meet_at = now + 250;
    }
  }
