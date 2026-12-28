/* a5tream: live sound from one a5 machine to others, straight across the network (docs/A5TREAM.md).

     a5tream send [options] < sound      a5tream hear [options] > sound

   sound is 32 bit little endian stereo at 48 kHz, as a5pace gives and takes it, and moves in ticks of 9600 frames.
   the parts that decide anything have no sockets and no clocks, and are tested by themselves: a5chunk codes a tick,
   a5rate is the throttle, a5jit is the listener's buffer, a5seal keeps it secret. a5meet finds the others. this file
   is the packets, the threads and the clocks.

   a network needs a clock, and a5pace must not have one: that is why this is a program of its own. it never holds
   a5pace up.

   a packet: "a5T1", the program's id (8), a number never used twice (8), then sealed: a type, and what goes with it;
   then the proof (16). numbers are little endian. ids are new each time a program starts, and a message says whose id
   it is for, so nothing kept from an earlier run is believed:

     hello  role, to, and that is all: "I am here". to is 0 until the other is known
     report to, ts, next tick to be heard, highest packet number, packets, bytes, way there, pieces wanted
     data   shift, piece, pieces, again, tick, packet number, ts, ts of the last report, its age, length, crc, the bytes
     bye    ticks in all
     keep   nothing: the sound has stopped coming, the sender has not */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "a5chunk.h"
#include "a5jit.h"
#include "a5meet.h"
#include "a5rate.h"
#include "a5seal.h"
#include "ctlsrv.h"
#include "plat.h"

#define TICK_BYTES ( ASP_TICK * A5CHUNK_CH * 4 )
#define TICK_MS 200
#define HEAD 20
#define PACKET 1400
#define DATA_HEAD 34
#define HEARERS 16
#define KEPT 64 /* coded ticks kept for sending again */
#define QUEUE 8192 /* pieces */
#define SOURCE 16 /* ticks between the reader and the network */
#define WANTS 40
#define KNOWN 64
#define MARGIN_MS 200 /* a tick should be there this long before it is due */
#define HUSH_MS 300   /* no report for so long: the line is cut */

enum
  {
  HELLO = 1,
  REPORT,
  DATA,
  BYE,
  KEEP
  };

typedef struct
  {
  int send, port, ctl, max, start, depth, buffer, most, card, verbose, far, from;
  int64_t seconds;
  char room[100], secret[200], meet[400], stun[200], peer[200], name[32], map[400];
  } Options;

/* what both sides have */
typedef struct
  {
  int fd, port, far;
  unsigned char id[8], room_key[A5SEAL_KEY], key[A5SEAL_KEY];
  uint64_t number;
  A5Meet *meet;
  struct sockaddr_in peer, stun;
  unsigned char stun_id[12];
  int64_t stun_at, meet_at, hello_at;
  A5MeetPeer other[A5MEET_PEERS];
  int others;

  struct
    {
    unsigned char id[8], key[A5SEAL_KEY];
    uint64_t number;
    int used;
    } known[KNOWN];

  int known_at;
  CtlSrv *ctl;
  } Net;

typedef struct
  {
  size_t len;
  uint32_t crc;
  unsigned char data[];
  } Coded;

typedef struct
  {
  int64_t tick;
  Coded *at[32]; /* by shift */
  } Kept;

typedef struct
  {
  uint32_t tick;
  unsigned char piece;
  } Piece;

typedef struct
  {
  Piece *p;
  int from, n;
  size_t bytes;
  } Queue;

/* a listener, as the sender knows it */
typedef struct
  {
  int used, awake, first;
  unsigned char id[8];
  struct sockaddr_in at;
  A5Rate rate;
  Queue fresh, again;
  int64_t heard, paced, purse, said; /* ms; purse: bytes that may go now, times 1000 */
  uint32_t pn, ts;
  int64_t next; /* the tick it hears now */

  struct
    {
    int64_t tick;
    int shift;
    } sent[KEPT];

  int64_t bytes, resent, skipped, ticks;
  } Hearer;

typedef struct
  {
  Net net;
  Options *o;
  pthread_mutex_t lock;
  pthread_cond_t room;
  int wake[2], from, n, done; /* the ticks read and not yet sent */
  int32_t *source;
  A5Chunk *chunk;
  Kept kept[KEPT];
  Hearer h[HEARERS];
  uint32_t ticks;
  } Sender;

typedef struct
  {
  Net net;
  Options *o;
  pthread_mutex_t lock; /* the buffer, and the counts */
  A5Jit *jit;
  int locked, begun, fresh;
  unsigned char from[8];
  struct sockaddr_in at;
  int64_t heard, reported;
  uint32_t high, count, bytes, ts;
  int64_t ts_at;
  int32_t way;
  int have_way, rtt, bits, bad, stop;
  } Listener;

static volatile sig_atomic_t stopped;

// a signal to stop
static void on_signal( int s )
  {
  (void)s;
  stopped = 1;
  }

// ms since some moment
static int64_t now_ms( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_MONOTONIC, &t );
  return t.tv_sec * (int64_t)1000 + t.tv_nsec / 1000000;
  }

// a line to the player
static void say( const char *form, ... )
  {
  char b[600];
  va_list ap;
  va_start( ap, form );
  vsnprintf( b, sizeof b, form, ap );
  va_end( ap );
  fprintf( stderr, "a5tream: %s\n", b );
  }

// a fault that ends the program
static void die( const char *why )
  {
  say( "%s", why );
  exit( 2 );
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
static void put( Net *net, const struct sockaddr_in *to, unsigned char *packet, size_t n )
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
static int take( Net *net, unsigned char *p, size_t most, struct sockaddr_in *from )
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
  if( p[HEAD] != DATA )
    {
    if( number <= net->known[k].number )
      return 0;
    net->known[k].number = number;
    }
  return body;
  }

// "I am here"
static void hello( Net *net, const struct sockaddr_in *to, char role, const unsigned char *whom )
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
  put( net, to, p, 10 );
  }

// open the socket, make the keys, and find out who is about
static void net_open( Net *net, Options *o )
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
    net->meet = a5meet_open( o->meet, net->room_key, id, o->send ? 's' : 'h', o->name, net->port );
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
    }
  say( "UDP port %d", net->port );
  }

// now and then: the STUN question, and what the meeting page knows
static void net_care( Net *net, int64_t now )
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

/* ------------------------------------------------------------------ the sender */

// add a piece. at the back
static void push( Queue *q, uint32_t tick, int piece, size_t bytes )
  {
  if( q->n == QUEUE )
    return;
  Piece *p = q->p + ( q->from + q->n++ ) % QUEUE;
  p->tick = tick;
  p->piece = (unsigned char)piece;
  q->bytes += bytes;
  }

// is it waiting already
static int queued( const Queue *q, uint32_t tick, int piece )
  {
  for( int i = 0; i < q->n; i++ )
    {
    const Piece *p = q->p + ( q->from + i ) % QUEUE;
    if( p->tick == tick && p->piece == piece )
      return 1;
    }
  return 0;
  }

// forget all that waits
static void empty( Queue *q )
  {
  q->from = q->n = 0;
  q->bytes = 0;
  }

// a coded tick still kept, or NULL
static Coded *coded( Sender *s, int64_t tick, int shift )
  {
  Kept *k = s->kept + tick % KEPT;
  return k->tick == tick && shift >= 0 ? k->at[shift] : NULL;
  }

// the bytes of one piece
static size_t piece_bytes( const Coded *c, int piece )
  {
  size_t at = (size_t)piece * A5JIT_PIECE;
  return at >= c->len ? 0 : c->len - at < A5JIT_PIECE ? c->len - at : A5JIT_PIECE;
  }

typedef struct
  {
  Sender *s;
  const int32_t *pcm;
  uint32_t tick;
  } Sizing;

// code the tick at a shift, unless that is done already
static Coded *code( Sizing *z, int shift )
  {
  static unsigned char out[A5CHUNK_BYTES];
  Kept *k = z->s->kept + z->tick % KEPT;
  if( k->at[shift] )
    return k->at[shift];

  uint32_t crc;
  size_t n = a5chunk_code( z->s->chunk, z->pcm, shift, out, &crc );
  if( ! n || n > A5JIT_PIECE * A5JIT_PIECES )
    die( "the codec failed" );
  Coded *c = malloc( sizeof *c + n );
  if( ! c )
    die( "no memory" );
  c->len = n;
  c->crc = crc;
  memcpy( c->data, out, n );
  return k->at[shift] = c;
  }

// for the throttle: what a depth would cost, with the packets' own bytes
static size_t size_at( void *user, int depth )
  {
  Sizing *z = user;
  size_t n = code( z, a5chunk_shift( z->pcm, depth, z->s->o->depth ) )->len;
  return n + ( n / A5JIT_PIECE + 1 ) * ( HEAD + DATA_HEAD + A5SEAL_TAG );
  }

// a tick from the source, to everyone awake
static void send_tick( Sender *s, const int32_t *pcm )
  {
  Sizing z = { s, pcm, s->ticks++ };
  Kept *k = s->kept + z.tick % KEPT;
  for( int i = 0; i < 32; i++ )
    {
    free( k->at[i] );
    k->at[i] = NULL;
    }
  k->tick = z.tick;

  for( int i = 0; i < HEARERS; i++ )
    {
    Hearer *h = s->h + i;
    if( ! h->used || ! h->awake )
      continue;
    h->sent[z.tick % KEPT].tick = z.tick;
    h->sent[z.tick % KEPT].shift = -1;
    h->ticks++;
    int depth = a5rate_depth( &h->rate, h->fresh.bytes + h->again.bytes,
                              (int)( z.tick - h->next ) * TICK_MS - MARGIN_MS, size_at, &z );
    if( ! depth )
      {
      h->skipped++;
      continue;
      }
    int shift = a5chunk_shift( pcm, depth, s->o->depth );
    Coded *c = code( &z, shift );
    h->sent[z.tick % KEPT].shift = shift;
    for( int p = 0; (size_t)p * A5JIT_PIECE < c->len; p++ )
      push( &h->fresh, z.tick, p, piece_bytes( c, p ) );
    }
  }

// one data packet. returns its bytes, 0 if the piece is no longer worth sending
static size_t send_piece( Sender *s, Hearer *h, const Piece *p, int again, int64_t now )
  {
  int64_t tick = p->tick;
  if( h->sent[tick % KEPT].tick != tick || tick < h->next )
    return 0;
  int shift = h->sent[tick % KEPT].shift;
  Coded *c = coded( s, tick, shift );
  size_t n = c ? piece_bytes( c, p->piece ) : 0;
  if( ! n )
    return 0;

  unsigned char b[PACKET], *d = b + HEAD;
  d[0] = DATA;
  d[1] = (unsigned char)shift;
  d[2] = p->piece;
  d[3] = (unsigned char)( ( c->len + A5JIT_PIECE - 1 ) / A5JIT_PIECE );
  d[4] = (unsigned char)again;
  d[5] = 0;
  asp_st32( d + 6, p->tick );
  asp_st32( d + 10, ++h->pn );
  asp_st32( d + 14, (uint32_t)now );
  asp_st32( d + 18, h->ts );
  asp_st32( d + 22, (uint32_t)( now - h->heard ) );
  asp_st32( d + 26, (uint32_t)c->len );
  asp_st32( d + 30, c->crc );
  memcpy( d + DATA_HEAD, c->data + (size_t)p->piece * A5JIT_PIECE, n );
  put( &s->net, &h->at, b, DATA_HEAD + n );
  return HEAD + DATA_HEAD + n + A5SEAL_TAG;
  }

// send what the throttle lets go now: what was asked for again first
static void pace( Sender *s, Hearer *h, int64_t now )
  {
  int64_t most = h->rate.rate * 20;
  if( most < 3 * PACKET * 1000 )
    most = 3 * PACKET * 1000;
  h->purse += h->rate.rate * ( now - h->paced );
  h->paced = now;
  if( h->purse > most )
    h->purse = most;

  // the line is cut: what goes now is lost, so keep it
  if( now - h->heard > HUSH_MS )
    return;

  while( h->purse > 0 && ( h->again.n || h->fresh.n ) )
    {
    int again = h->again.n > 0;
    Queue *q = again ? &h->again : &h->fresh;
    Piece p = q->p[q->from];
    q->from = ( q->from + 1 ) % QUEUE;
    q->n--;
    size_t n = send_piece( s, h, &p, again, now );
    Coded *c = h->sent[p.tick % KEPT].tick == p.tick ? coded( s, p.tick, h->sent[p.tick % KEPT].shift ) : NULL;
    size_t was = c ? piece_bytes( c, p.piece ) : 0;
    q->bytes = q->n && q->bytes > was ? q->bytes - was : 0;
    if( ! n )
      continue;
    h->purse -= (int64_t)n * 1000;
    h->bytes += (int64_t)n;
    h->resent += again;
    h->said = now;
    }
  }

// the listener with this id, a new place for it, or NULL
static Hearer *hearer( Sender *s, const unsigned char *id, int make )
  {
  Hearer *spare = NULL;
  for( int i = 0; i < HEARERS; i++ )
    {
    if( s->h[i].used && ! memcmp( s->h[i].id, id, 8 ) )
      return s->h + i;
    if( ! s->h[i].used && ! spare )
      spare = s->h + i;
    }
  if( ! make || ! spare )
    return NULL;

  Piece *a = spare->fresh.p ? spare->fresh.p : malloc( QUEUE * sizeof *a );
  Piece *b = spare->again.p ? spare->again.p : malloc( QUEUE * sizeof *b );
  memset( spare, 0, sizeof *spare );
  spare->fresh.p = a;
  spare->again.p = b;
  if( ! a || ! b )
    return NULL;
  memcpy( spare->id, id, 8 );
  spare->used = 1;
  for( int i = 0; i < KEPT; i++ )
    spare->sent[i].tick = -1;
  a5rate_start( &spare->rate, now_ms(), s->o->start, s->o->max );
  return spare;
  }

// a listener is there, and has proved it is there now
static Hearer *awake( Sender *s, const unsigned char *id, const struct sockaddr_in *from, int64_t now )
  {
  Hearer *h = hearer( s, id, 1 );
  if( ! h )
    return NULL;
  if( ! h->awake )
    {
    say( "listener %02x%02x at %s:%d", id[0], id[1], inet_ntoa( from->sin_addr ), ntohs( from->sin_port ) );
    h->awake = 1;
    h->paced = now;
    h->purse = 0;
    empty( &h->fresh );
    empty( &h->again );
    a5rate_again( &h->rate, now );
    }
  // a short cut in the line says nothing about its speed
  else if( now - h->heard > HUSH_MS )
    a5rate_again( &h->rate, now );
  h->at = *from;
  h->heard = now;
  return h;
  }

// a report: feed the throttle, and queue what was asked for
static void on_report( Sender *s, const unsigned char *p, int n, const unsigned char *id,
                       const struct sockaddr_in *from, int64_t now )
  {
  if( n < 35 || memcmp( p + 1, s->net.id, 8 ) )
    return;
  Hearer *h = awake( s, id, from, now );
  if( ! h )
    return;

  h->ts = asp_ld32( p + 9 );
  h->next = (int32_t)asp_ld32( p + 13 );
  if( p[33] )
    a5rate_report( &h->rate, now, asp_ld32( p + 17 ), asp_ld32( p + 21 ), asp_ld32( p + 25 ),
                   (int32_t)asp_ld32( p + 29 ) );

  int wants = p[34];
  const unsigned char *w = p + 35;
  for( int i = 0; i < wants && w + 14 <= p + n; i++, w += 14 )
    {
    uint32_t tick = asp_ld32( w );
    int shift = h->sent[tick % KEPT].tick == tick ? h->sent[tick % KEPT].shift : -1;
    Coded *c = coded( s, tick, shift );
    if( ! c || tick < h->next )
      continue;
    for( int k = 0; k < A5JIT_PIECES; k++ )
      if( w[4 + k / 8] >> ( k % 8 ) & 1 && piece_bytes( c, k ) && ! queued( &h->again, tick, k ) )
        push( &h->again, tick, k, piece_bytes( c, k ) );
    }
  }

// all that has come from the network
static void sender_take( Sender *s, int64_t now )
  {
  unsigned char p[2048];
  struct sockaddr_in from;
  int n;
  while( ( n = take( &s->net, p, sizeof p, &from ) ) >= 0 )
    {
    const unsigned char *d = p + HEAD;
    if( n >= 10 && d[0] == HELLO && d[1] == 'h' )
      {
      // it knows our id, so this is no old copy
      if( ! memcmp( d + 2, s->net.id, 8 ) )
        awake( s, p + 4, &from, now );
      hello( &s->net, &from, 's', p + 4 );
      }
    else if( n && d[0] == REPORT )
      on_report( s, d, n, p + 4, &from, now );
    }
  }

// hellos to those who are in the room and not yet with us; and those with us who have gone quiet
static void sender_care( Sender *s, int64_t now )
  {
  net_care( &s->net, now );
  int awake_n = 0;
  for( int i = 0; i < HEARERS; i++ )
    {
    Hearer *h = s->h + i;
    if( ! h->used )
      continue;
    if( h->awake && now - h->heard > 1000 )
      {
      say( "listener %02x%02x has gone quiet", h->id[0], h->id[1] );
      h->awake = 0;
      }
    if( now - h->heard > 60000 )
      h->used = 0;
    if( h->awake && now - h->said > 500 )
      {
      unsigned char b[HEAD + 1 + A5SEAL_TAG];
      b[HEAD] = KEEP;
      put( &s->net, &h->at, b, 1 );
      h->said = now;
      }
    awake_n += h->awake;
    }

  if( now < s->net.hello_at )
    return;
  s->net.hello_at = now + 250;
  if( s->net.meet )
    a5meet_every( s->net.meet, awake_n ? 5000 : 3000 );
  if( s->net.peer.sin_port && ! awake_n )
    hello( &s->net, &s->net.peer, 's', NULL );

  for( int i = 0; i < s->net.others; i++ )
    {
    A5MeetPeer *o = s->net.other + i;
    unsigned char id[8];
    unsigned v;
    for( int k = 0; k < 8 && sscanf( o->id + 2 * k, "%2x", &v ) == 1; k++ )
      id[k] = (unsigned char)v;
    Hearer *h = hearer( s, id, 0 );
    if( o->role != 'h' || ( h && h->awake ) )
      continue;
    for( int k = 0; k < o->n; k++ )
      hello( &s->net, o->at + k, 's', id );
    }
  }

// a command from the control port: STATUS, MAX n, DEPTH n, QUIT
static void sender_command( void *user, int client, const char *line )
  {
  Sender *s = user;
  CtlSrv *c = s->net.ctl;
  int v;
  if( ! strcmp( line, "QUIT" ) )
    stopped = 1;
  else if( sscanf( line, "MAX %d", &v ) == 1 && v >= 0 && v <= 1000000 )
    {
    s->o->max = v;
    for( int i = 0; i < HEARERS; i++ )
      if( s->h[i].used )
        a5rate_most( &s->h[i].rate, v );
    }
  else if( sscanf( line, "DEPTH %d", &v ) == 1 && v >= A5CHUNK_MIN && v <= A5CHUNK_MAX )
    s->o->depth = v;
  else if( ! strcmp( line, "STATUS" ) )
    {
    char t[200] = "not used";
    if( s->net.meet )
      a5meet_state( s->net.meet, t, sizeof t );
    ctl_say( c, client, "ticks=%u max=%d depth=%d meeting=\"%s\"", s->ticks, s->o->max, s->o->depth, t );
    for( int i = 0; i < HEARERS; i++ )
      {
      Hearer *h = s->h + i;
      if( h->used )
        ctl_say( c, client,
                 "listener=%02x%02x awake=%d at=%s:%d kbit=%d arrived=%d bits=%d held=%d lost=%d waiting=%zu cuts=%d "
                 "ticks=%lld skipped=%lld resent=%lld",
                 h->id[0], h->id[1], h->awake, inet_ntoa( h->at.sin_addr ), ntohs( h->at.sin_port ),
                 (int)( h->rate.rate / 125 ), (int)( h->rate.arrived / 125 ), h->rate.depth, h->rate.held, h->rate.lost,
                 h->fresh.bytes + h->again.bytes, h->rate.cuts, (long long)h->ticks, (long long)h->skipped,
                 (long long)h->resent );
      }
    }
  else
    {
    ctl_err( c, client, "STATUS, MAX kbit, DEPTH 8 to 32, or QUIT" );
    return;
    }
  ctl_ok( c, client );
  }

// a line a second about each listener
static void sender_status( Sender *s )
  {
  for( int i = 0; i < HEARERS; i++ )
    {
    Hearer *h = s->h + i;
    if( h->used && h->awake )
      say( "to %02x%02x: %d kbit/s, %d bits, held up %d ms, lost %d/1000, waiting %zu, cuts %d, left out %lld, again "
           "%lld",
           h->id[0], h->id[1], (int)( h->rate.rate / 125 ), h->rate.depth, h->rate.held, h->rate.lost,
           h->fresh.bytes + h->again.bytes, h->rate.cuts, (long long)h->skipped, (long long)h->resent );
    }
  }

// wait until a moment, given in ns from a start. a signal ends the wait
static void until( const struct timespec *from, int64_t ns )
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

// the reader: whole ticks from stdin. a file is read at the speed of the clock, anything else at its own. the last
// tick is filled up with silence
static void *reader( void *user )
  {
  Sender *s = user;
  struct stat st;
  struct timespec from;
  int file = fstat( 0, &st ) == 0 && S_ISREG( st.st_mode ), end = 0;
  unsigned char *b = malloc( TICK_BYTES );
  clock_gettime( CLOCK_MONOTONIC, &from );

  for( int64_t k = 0; b && ! end && ! stopped; k++ )
    {
    size_t got = 0;
    while( got < TICK_BYTES && ! stopped )
      {
      ssize_t n = read( 0, b + got, TICK_BYTES - got );
      if( n < 0 && errno == EINTR )
        continue;
      if( n <= 0 )
        {
        end = 1;
        break;
        }
      got += (size_t)n;
      }
    if( ! got )
      break;
    memset( b + got, 0, TICK_BYTES - got );
    if( file )
      until( &from, ( k + 1 ) * TICK_MS * 1000000 );

    pthread_mutex_lock( &s->lock );
    while( s->n == SOURCE && ! stopped )
      pthread_cond_wait( &s->room, &s->lock );
    if( s->n < SOURCE )
      {
      int32_t *to = s->source + (size_t)( ( s->from + s->n ) % SOURCE ) * ASP_TICK * A5CHUNK_CH;
      for( int i = 0; i < ASP_TICK * A5CHUNK_CH; i++ )
        to[i] = (int32_t)asp_ld32( b + 4 * ( s->o->from == 1 ? i & ~1 : s->o->from == 2 ? i | 1 : i ) );
      s->n++;
      }
    pthread_mutex_unlock( &s->lock );
    if( write( s->wake[1], "", 1 ) < 0 )
      break;
    }

  free( b );
  pthread_mutex_lock( &s->lock );
  s->done = 1;
  pthread_mutex_unlock( &s->lock );
  return NULL;
  }

// tell everyone how long it was
static void goodbye( Sender *s )
  {
  for( int i = 0; i < HEARERS; i++ )
    if( s->h[i].used && s->h[i].awake )
      {
      unsigned char b[HEAD + 5 + A5SEAL_TAG];
      b[HEAD] = BYE;
      asp_st32( b + HEAD + 1, s->ticks );
      put( &s->net, &s->h[i].at, b, 5 );
      }
  }

// is anyone still waiting for the end
static int listening( Sender *s )
  {
  for( int i = 0; i < HEARERS; i++ )
    if( s->h[i].used && s->h[i].awake && s->h[i].next < (int64_t)s->ticks )
      return 1;
  return 0;
  }

// send
static int run_send( Options *o )
  {
  Sender *s = calloc( 1, sizeof *s );
  pthread_t thread;
  if( ! s )
    die( "no memory" );
  s->o = o;
  s->source = malloc( (size_t)SOURCE * TICK_BYTES );
  s->chunk = a5chunk_new();
  if( ! s->source || ! s->chunk || pipe2( s->wake, O_NONBLOCK | O_CLOEXEC ) )
    die( "cannot start" );
  for( int i = 0; i < KEPT; i++ )
    s->kept[i].tick = -1;
  pthread_mutex_init( &s->lock, NULL );
  pthread_cond_init( &s->room, NULL );
  net_open( &s->net, o );
  if( pthread_create( &thread, NULL, reader, s ) )
    die( "cannot start a thread" );

  int32_t *pcm = malloc( TICK_BYTES );
  int64_t told = 0, ended = 0, bye = 0;
  while( ! stopped && pcm )
    {
    int waiting = 0;
    for( int i = 0; i < HEARERS; i++ )
      waiting |= s->h[i].used && ( s->h[i].fresh.n || s->h[i].again.n );
    struct pollfd p[2] = { { s->net.fd, POLLIN, 0 }, { s->wake[0], POLLIN, 0 } };
    poll( p, 2, waiting ? 2 : 20 );

    char junk[64];
    while( read( s->wake[0], junk, sizeof junk ) > 0 )
      {
      }
    int64_t now = now_ms();
    sender_take( s, now );

    for( ;; )
      {
      pthread_mutex_lock( &s->lock );
      int have = s->n > 0, done = s->done;
      if( have )
        {
        memcpy( pcm, s->source + (size_t)s->from * ASP_TICK * A5CHUNK_CH, TICK_BYTES );
        s->from = ( s->from + 1 ) % SOURCE;
        s->n--;
        pthread_cond_signal( &s->room );
        }
      pthread_mutex_unlock( &s->lock );
      if( have )
        send_tick( s, pcm );
      else
        {
        if( done && ! ended )
          ended = now;
        break;
        }
      }

    now = now_ms();
    for( int i = 0; i < HEARERS; i++ )
      if( s->h[i].used && s->h[i].awake )
        pace( s, s->h + i, now );
    sender_care( s, now );
    if( s->net.ctl )
      ctl_poll( s->net.ctl, sender_command, s );
    if( o->verbose && now - told >= 1000 )
      {
      sender_status( s );
      told = now;
      }

    // the end: stay until the listeners have heard it all, or 12 s
    if( ended && now - bye > 200 )
      {
      goodbye( s );
      bye = now;
      if( now - ended > 1000 && ( ! listening( s ) || now - ended > 12000 ) )
        break;
      }
    }

  goodbye( s );
  say( "sent %u ticks", s->ticks );
  for( int i = 0; i < HEARERS; i++ )
    if( s->h[i].ticks )
      say( "listener %02x%02x: %lld ticks, left out %lld, pieces sent again %lld, %lld bytes", s->h[i].id[0],
           s->h[i].id[1], (long long)s->h[i].ticks, (long long)s->h[i].skipped, (long long)s->h[i].resent,
           (long long)s->h[i].bytes );
  a5meet_close( s->net.meet );
  if( s->net.ctl )
    ctl_close( s->net.ctl );
  return 0;
  }

/* ------------------------------------------------------------------ the listener */

// found one: it knows our id, so this is no old copy
static void lock_on( Listener *l, const unsigned char *id, const struct sockaddr_in *from, int64_t now )
  {
  int same = l->begun && ! memcmp( l->from, id, 8 );
  say( "%s %02x%02x at %s:%d", same ? "back with sender" : "sender", id[0], id[1], inet_ntoa( from->sin_addr ),
       ntohs( from->sin_port ) );
  l->locked = 1;
  l->at = *from;
  l->heard = now;
  l->reported = 0;
  if( same )
    return;
  memcpy( l->from, id, 8 );
  l->begun = l->fresh = 1;
  l->high = l->count = l->bytes = 0;
  l->have_way = 0;
  }

// a piece of sound
static void on_data( Listener *l, const unsigned char *d, int n, int64_t now )
  {
  if( n <= DATA_HEAD || d[1] > 31 )
    return;
  A5JitHead h;
  h.tick = asp_ld32( d + 6 );
  h.pieces = d[3];
  h.len = (int)asp_ld32( d + 26 );
  h.crc = asp_ld32( d + 30 );
  uint32_t pn = asp_ld32( d + 10 ), ts = asp_ld32( d + 14 ), echo = asp_ld32( d + 18 );

  if( l->fresh )
    {
    a5jit_start( l->jit, h.tick, l->o->buffer / TICK_MS );
    a5jit_most( l->jit, l->o->most / TICK_MS );
    l->fresh = 0;
    }
  if( a5jit_put( l->jit, &h, d[2], d[4], d + DATA_HEAD, n - DATA_HEAD ) < 0 )
    return;

  if( (int32_t)( pn - l->high ) > 0 )
    l->high = pn;
  l->count++;
  l->bytes += (uint32_t)( HEAD + n + A5SEAL_TAG );
  int32_t way = (int32_t)( (uint32_t)now - ts );
  if( ! l->have_way || way < l->way )
    l->way = way;
  l->have_way = 1;
  if( echo )
    l->rtt = (int)( (uint32_t)now - echo - asp_ld32( d + 22 ) );
  l->bits = 32 - d[1];
  }

// how it is here, and what is missing
static void report( Listener *l, int64_t now )
  {
  unsigned char b[PACKET], *p = b + HEAD;
  A5JitWant w[WANTS];
  int again = l->rtt * 3 / 2 + 60;
  if( again < 120 )
    again = 120;
  if( again > 1000 )
    again = 1000;
  int n = l->fresh ? 0 : a5jit_wants( l->jit, now, 20, again, w, WANTS );

  p[0] = REPORT;
  memcpy( p + 1, l->from, 8 );
  asp_st32( p + 9, (uint32_t)now );
  asp_st32( p + 13, (uint32_t)( l->fresh ? 0 : a5jit_next( l->jit ) ) );
  asp_st32( p + 17, l->high );
  asp_st32( p + 21, l->count );
  asp_st32( p + 25, l->bytes );
  asp_st32( p + 29, (uint32_t)l->way );
  p[33] = (unsigned char)l->have_way;
  p[34] = (unsigned char)n;
  for( int i = 0; i < n; i++ )
    {
    asp_st32( p + 35 + 14 * i, w[i].tick );
    memcpy( p + 39 + 14 * i, w[i].bits, 10 );
    }
  put( &l->net, &l->at, b, (size_t)( 35 + 14 * n ) );
  l->have_way = 0;
  l->reported = now;
  }

// all that has come from the network
static void listener_take( Listener *l, int64_t now )
  {
  unsigned char p[2048];
  struct sockaddr_in from;
  int n;
  while( ( n = take( &l->net, p, sizeof p, &from ) ) >= 0 )
    {
    const unsigned char *d = p + HEAD;
    if( n >= 10 && d[0] == HELLO && d[1] == 's' )
      {
      int mine = ! memcmp( d + 2, l->net.id, 8 );
      if( ! l->locked && mine )
        lock_on( l, p + 4, &from, now );
      if( ! l->locked )
        hello( &l->net, &from, 'h', p + 4 );
      }
    if( ! n || ! l->locked || memcmp( p + 4, l->from, 8 ) )
      continue;
    l->heard = now;
    if( d[0] == DATA )
      on_data( l, d, n, now );
    else if( d[0] == BYE && n >= 5 )
      a5jit_end( l->jit, asp_ld32( d + 1 ) );
    }
  }

// look for a sender, or keep the one we have
static void listener_care( Listener *l, int64_t now )
  {
  net_care( &l->net, now );
  if( l->locked && now - l->heard > 3000 )
    {
    say( "nothing from the sender for 3 s: looking for it" );
    l->locked = 0;
    }
  if( l->net.meet )
    a5meet_every( l->net.meet, l->locked ? 0 : 3000 );
  if( l->locked )
    {
    if( now - l->reported >= 50 )
      report( l, now );
    return;
    }

  if( now < l->net.hello_at )
    return;
  l->net.hello_at = now + 250;
  if( l->net.peer.sin_port )
    hello( &l->net, &l->net.peer, 'h', NULL );
  if( l->begun )
    hello( &l->net, &l->at, 'h', l->from );
  for( int i = 0; i < l->net.others; i++ )
    for( int k = 0; k < l->net.other[i].n && l->net.other[i].role == 's'; k++ )
      hello( &l->net, l->net.other[i].at + k, 'h', NULL );
  }

// the counts, on one line
static void counts( Listener *l, char *t, size_t n )
  {
  A5JitCount c = a5jit_count( l->jit );
  snprintf(
      t, n,
      "frames=%lld ticks=%lld played=%lld gaps=%lld holds=%lld waits=%lld bad=%d skips=%lld shifts=%lld late=%lld "
      "ahead=%d buffer=%d bits=%d rtt=%d connected=%d",
      (long long)c.out * ASP_TICK, (long long)c.out, (long long)c.played, (long long)c.gaps, (long long)c.holds,
      (long long)c.waits, l->bad, (long long)c.skips, (long long)c.shifts, (long long)c.late, a5jit_ahead( l->jit ),
      a5jit_buffer( l->jit ), l->bits, l->rtt, l->locked );
  }

// a command from the control port: STATUS, QUIT. the lock is held
static void listener_command( void *user, int client, const char *line )
  {
  Listener *l = user;
  char t[600];
  if( ! strcmp( line, "QUIT" ) )
    stopped = 1;
  else if( ! strcmp( line, "STATUS" ) )
    {
    counts( l, t, sizeof t );
    ctl_say( l->net.ctl, client, "%s", t );
    snprintf( t, sizeof t, "not used" );
    if( l->net.meet )
      a5meet_state( l->net.meet, t, sizeof t );
    ctl_say( l->net.ctl, client, "meeting=\"%s\"", t );
    }
  else
    {
    ctl_err( l->net.ctl, client, "STATUS or QUIT" );
    return;
    }
  ctl_ok( l->net.ctl, client );
  }

// the network's thread
static void *listener_net( void *user )
  {
  Listener *l = user;
  int64_t told = 0;
  while( ! l->stop )
    {
    struct pollfd p = { l->net.fd, POLLIN, 0 };
    poll( &p, 1, 10 );
    int64_t now = now_ms();
    pthread_mutex_lock( &l->lock );
    listener_take( l, now );
    listener_care( l, now );
    if( l->net.ctl )
      ctl_poll( l->net.ctl, listener_command, l );
    char t[600] = "";
    if( l->o->verbose && now - told >= 1000 )
      {
      counts( l, t, sizeof t );
      told = now;
      }
    pthread_mutex_unlock( &l->lock );
    if( t[0] )
      say( "%s", t );
    }
  return NULL;
  }

// all of a tick, however many writes it takes. 0 ok
static int write_all( const unsigned char *b, size_t n )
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

// hear: one tick out for every tick of time, whatever the network does
static int run_hear( Options *o )
  {
  Listener *l = calloc( 1, sizeof *l );
  pthread_t thread;
  if( ! l )
    die( "no memory" );
  l->o = o;
  l->jit = a5jit_new();
  unsigned char *data = malloc( A5JIT_PIECE * A5JIT_PIECES ), *bytes = malloc( TICK_BYTES );
  int32_t *pcm = malloc( TICK_BYTES );
  if( ! l->jit || ! data || ! bytes || ! pcm )
    die( "no memory" );
  FILE *map = o->map[0] ? fopen( o->map, "w" ) : NULL;
  if( o->map[0] && ! map )
    die( "cannot write the --map file" );
  pthread_mutex_init( &l->lock, NULL );
  net_open( &l->net, o );
  if( pthread_create( &thread, NULL, listener_net, l ) )
    die( "cannot start a thread" );

  struct timespec from;
  clock_gettime( CLOCK_MONOTONIC, &from );
  int64_t ticks = o->seconds * 5, quiet = 0, k;
  static const char *name[] = { "wait", "play", "gap", "hold" };
  for( k = 0; ! stopped && ( ! ticks || k < ticks ); k++ )
    {
    if( ! o->card )
      until( &from, k * TICK_MS * 1000000 );
    if( stopped )
      break;

    A5JitHead h = { 0, 0, 0, 0 };
    pthread_mutex_lock( &l->lock );
    A5JitWhat what = a5jit_due( l->jit, &h, data );
    pthread_mutex_unlock( &l->lock );

    int good = what == A5J_PLAY && ! a5chunk_decode( data, (size_t)h.len, h.crc, pcm );
    if( what == A5J_PLAY && ! good )
      l->bad++;
    if( ! good )
      memset( pcm, 0, TICK_BYTES );
    for( int i = 0; i < ASP_TICK * A5CHUNK_CH; i++ )
      asp_st32( bytes + 4 * i, (uint32_t)pcm[i] );

    if( good && quiet )
      say( "sound at %lld.%lld s, after %lld.%lld s of silence", (long long)k / 5, (long long)k % 5 * 2,
           (long long)quiet / 5, (long long)quiet % 5 * 2 );
    if( ! good && ! quiet && k )
      say( "silence from %lld.%lld s", (long long)k / 5, (long long)k % 5 * 2 );
    quiet = good ? 0 : quiet + 1;
    if( map )
      fprintf( map, "%lld %s %u\n", (long long)k, good ? "play" : what == A5J_PLAY ? "bad" : name[what], h.tick );
    if( write_all( bytes, TICK_BYTES ) )
      break;
    }

  l->stop = 1;
  pthread_join( thread, NULL );
  char t[600];
  counts( l, t, sizeof t );
  say( "%s", t );
  if( map )
    fclose( map );
  a5meet_close( l->net.meet );
  if( l->net.ctl )
    ctl_close( l->net.ctl );
  return 0;
  }

/* ------------------------------------------------------------------ options */

static const char USAGE[] =
    "a5tream send [options] < sound     send live sound (s32le, stereo, 48000) to everyone in the room\n"
    "a5tream hear [options] > sound     hear it: the count of samples is exact, and silence fills whatever did not "
    "come\n"
    "\n"
    "  --room NAME         the room. both sides need the same room and password\n"
    "  --key-file FILE     the password is the first line of this file\n"
    "  --meet URL          the meeting page, http://host/path/a5meet.php\n"
    "  --peer HOST:PORT    go straight to the other side, without the meeting page\n"
    "  --stun HOST:PORT    ask a STUN server how we look from outside (it learns our address)\n"
    "  --far               only by way of the internet: refuse addresses of the local network (for testing)\n"
  "  --port N            our UDP port (default: any)\n"
    "  --name NAME         what the others see\n"
    "  --config FILE       settings: lines of room=, key=, meet=, stun=, name= (default ~/.local/etc/a5tream.cfg)\n"
    "  --ctl PORT          a control port on this machine (1: any free one): STATUS, QUIT, and for send MAX, DEPTH\n"
    "  -v                  a line of figures every second\n"
    "send:\n"
    "  --max KBIT          never faster than this, for each listener (default: no limit)\n"
    "  --start KBIT        begin at this speed (default 1000)\n"
    "  --depth N           never more than the top N bits, 8 to 32 (default 32)\n"
    "  --from SIDE         left or right: that side of the source goes to both sides (default both, as it is)\n"
  "hear:\n"
    "  --buffer MS         how far behind to listen (default 1000)\n"
    "  --most MS           the buffer may grow to this by itself, when sound comes too late (default 5000). the same as\n"
  "                      --buffer: never, the sound keeps its place whatever is lost\n"
  "  --card              whatever reads the sound sets the pace (aplay). without it, this machine's clock does\n"
    "  --seconds N         stop after exactly this long\n"
    "  --map FILE          write what each tick was: its place, play gap hold wait or bad, and the sender's tick\n";

// one setting, by name. 0 if there is none of that name
static int setting( Options *o, const char *name, const char *value )
  {
  struct
    {
    const char *name;
    char *to;
    size_t n;
    } all[] = { { "room", o->room, sizeof o->room }, { "key", o->secret, sizeof o->secret },
                { "meet", o->meet, sizeof o->meet }, { "stun", o->stun, sizeof o->stun },
                { "peer", o->peer, sizeof o->peer }, { "name", o->name, sizeof o->name },
                { "map", o->map, sizeof o->map } };

  for( size_t i = 0; i < sizeof all / sizeof *all; i++ )
    if( ! strcmp( name, all[i].name ) )
      {
      snprintf( all[i].to, all[i].n, "%s", value );
      return 1;
      }
  return 0;
  }

// the settings file. 0 ok, -1 if it cannot be read
static int config( Options *o, const char *file )
  {
  FILE *f = fopen( file, "r" );
  char line[600];
  struct stat st;
  if( ! f )
    return -1;
  if( fstat( fileno( f ), &st ) == 0 && S_ISREG( st.st_mode ) && st.st_mode & 077 )
    say( "others can read %s, and it may hold the password: chmod 600 it", file );
  while( fgets( line, sizeof line, f ) )
    {
    line[strcspn( line, "\r\n" )] = 0;
    char *eq = strchr( line, '=' );
    if( line[0] == '#' || ! eq )
      continue;
    *eq = 0;
    if( ! setting( o, line, eq + 1 ) )
      say( "%s: no setting %s", file, line );
    }
  fclose( f );
  return 0;
  }

// the password from its own file
static void key_file( Options *o, const char *file )
  {
  FILE *f = fopen( file, "r" );
  if( ! f || ! fgets( o->secret, sizeof o->secret, f ) )
    die( "cannot read the key file" );
  o->secret[strcspn( o->secret, "\r\n" )] = 0;
  fclose( f );
  }

// a number within bounds
static int number( const char *name, const char *v, int least, int most )
  {
  char *end;
  long n = strtol( v, &end, 10 );
  if( *end || ! *v || n < least || n > most )
    {
    say( "%s must be %d to %d", name, least, most );
    exit( 2 );
    }
  return (int)n;
  }

int main( int argc, char **argv )
  {
  Options o;
  memset( &o, 0, sizeof o );
  o.start = 1000;
  o.depth = 32;
  o.buffer = 1000;
  o.most = 5000;
  if( argc < 2 || ( strcmp( argv[1], "send" ) && strcmp( argv[1], "hear" ) ) )
    {
    fputs( USAGE, argc > 1 && ( ! strcmp( argv[1], "--help" ) || ! strcmp( argv[1], "-h" ) ) ? stdout : stderr );
    return argc > 1 && argv[1][0] == '-' ? 0 : 2;
    }
  o.send = ! strcmp( argv[1], "send" );
  gethostname( o.name, sizeof o.name - 1 );

  // the settings file first, so that the options win
  char file[400] = "";
  int given = 0;
  if( getenv( "HOME" ) )
    snprintf( file, sizeof file, "%s/.local/etc/a5tream.cfg", getenv( "HOME" ) );
  for( int i = 2; i + 1 < argc; i++ )
    if( ! strcmp( argv[i], "--config" ) )
      {
      snprintf( file, sizeof file, "%s", argv[i + 1] );
      given = 1;
      }
  if( config( &o, file ) && given )
    die( "cannot read the settings file" );

  for( int i = 2; i < argc; i++ )
    {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
    if( ! strcmp( a, "-v" ) )
      {
      o.verbose = 1;
      continue;
      }
    if( ! strcmp( a, "--card" ) )
      {
      o.card = 1;
      continue;
      }
    if( ! strcmp( a, "--far" ) )
      {
      o.far = 1;
      continue;
      }
    if( ! strcmp( a, "--help" ) )
      {
      fputs( USAGE, stdout );
      return 0;
      }
    if( strncmp( a, "--", 2 ) || i + 1 >= argc )
      {
      say( "what is %s? a5tream --help", a );
      return 2;
      }
    i++;
    if( ! strcmp( a, "--key-file" ) )
      key_file( &o, v );
    else if( ! strcmp( a, "--port" ) )
      o.port = number( a, v, 0, 65535 );
    else if( ! strcmp( a, "--ctl" ) )
      o.ctl = number( a, v, 0, 65535 );
    else if( ! strcmp( a, "--max" ) )
      o.max = number( a, v, 0, 1000000 );
    else if( ! strcmp( a, "--start" ) )
      o.start = number( a, v, 64, 1000000 );
    else if( ! strcmp( a, "--depth" ) )
      o.depth = number( a, v, A5CHUNK_MIN, A5CHUNK_MAX );
    else if( ! strcmp( a, "--buffer" ) )
      o.buffer = number( a, v, TICK_MS, 10000 );
    else if( ! strcmp( a, "--from" ) )
      {
      o.from = ! strcmp( v, "left" ) ? 1 : ! strcmp( v, "right" ) ? 2 : ! strcmp( v, "both" ) ? 0 : -1;
      if( o.from < 0 )
        die( "--from is left, right or both" );
      }
    else if( ! strcmp( a, "--most" ) )
      o.most = number( a, v, TICK_MS, 10000 );
    else if( ! strcmp( a, "--seconds" ) )
      o.seconds = number( a, v, 1, 100000000 );
    else if( strcmp( a, "--config" ) && ( ! strcmp( a, "--key" ) || ! setting( &o, a + 2, v ) ) )
      {
      say( "what is %s? a5tream --help", a );
      return 2;
      }
    }

  if( ! o.room[0] || ! o.secret[0] )
    die( "a room and a password are needed: --room and --key-file, or the settings file" );
  if( ! o.meet[0] && ! o.peer[0] && ! o.port )
    die( "no way to meet: give --meet or --peer, or --port and let the other side use --peer" );
  if( isatty( o.send ? 0 : 1 ) )
    die( o.send ? "sound is wanted on stdin" : "the sound goes to stdout: send it to a file or a program" );

  struct sigaction act;
  memset( &act, 0, sizeof act );
  act.sa_handler = on_signal;
  sigaction( SIGINT, &act, NULL );
  sigaction( SIGTERM, &act, NULL );
  signal( SIGPIPE, SIG_IGN );
  return o.send ? run_send( &o ) : run_hear( &o );
  }
