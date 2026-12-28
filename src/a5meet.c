/* finding each other, see a5meet.h */
#define _GNU_SOURCE
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "a5meet.h"
#include "plat.h"

#define WAIT_MS 5000
#define REPLY 200000
#define PLAIN 1200

struct A5Meet
  {
  pthread_t thread;
  pthread_mutex_t lock;
  pthread_cond_t wake;
  int stop, every, port, n;
  unsigned char key[A5SEAL_KEY];
  char room[65], id[17], role, name[32];
  char host[200], path[300], web[8];
  struct sockaddr_in seen; /* where a STUN server saw us, port 0 if not known */
  char web_ip[40]; /* where the page saw us */
  char state[160];
  A5MeetPeer peer[A5MEET_PEERS];
  };

// bytes to hex digits
static void to_hex( const unsigned char *p, size_t n, char *out )
  {
  for( size_t i = 0; i < n; i++ )
    sprintf( out + 2 * i, "%02x", p[i] );
  }

// hex digits to bytes; returns how many bytes, -1 if they are not hex
static int from_hex( const char *s, unsigned char *out, size_t most )
  {
  size_t n = strspn( s, "0123456789abcdef" );
  if( n % 2 || n / 2 > most )
    return -1;
  for( size_t i = 0; i < n / 2; i++ )
    {
    unsigned v;
    sscanf( s + 2 * i, "%2x", &v );
    out[i] = (unsigned char)v;
    }
  return (int)( n / 2 );
  }

// look a name up
int a5meet_find( const char *hostport, struct sockaddr_in *at )
  {
  char host[256];
  snprintf( host, sizeof host, "%s", hostport );
  char *colon = strrchr( host, ':' );
  if( ! colon )
    return -1;
  *colon = 0;

  struct addrinfo want, *got = NULL;
  memset( &want, 0, sizeof want );
  want.ai_family = AF_INET;
  want.ai_socktype = SOCK_DGRAM;
  if( getaddrinfo( host, colon + 1, &want, &got ) || ! got )
    return -1;
  memcpy( at, got->ai_addr, sizeof *at );
  freeaddrinfo( got );
  return 0;
  }

// a socket to the web server, connected within the time. -1 if not
static int dial( A5Meet *m )
  {
  struct addrinfo want, *got = NULL;
  memset( &want, 0, sizeof want );
  want.ai_family = AF_INET;
  want.ai_socktype = SOCK_STREAM;
  if( getaddrinfo( m->host, m->web, &want, &got ) || ! got )
    return -1;

  int fd = socket( AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0 ), bad = 0;
  socklen_t n = sizeof bad;
  struct pollfd p = { fd, POLLOUT, 0 };
  int ok = fd >= 0 && ( connect( fd, got->ai_addr, got->ai_addrlen ) == 0 || errno == EINPROGRESS ) &&
           poll( &p, 1, WAIT_MS ) == 1 && getsockopt( fd, SOL_SOCKET, SO_ERROR, &bad, &n ) == 0 && ! bad;
  freeaddrinfo( got );
  if( ok )
    return fd;
  if( fd >= 0 )
    close( fd );
  return -1;
  }

// post a form and read the answer. returns the http status, 0 if there was no answer
static int post( A5Meet *m, const char *form, char *reply )
  {
  int fd = dial( m ), status = 0;
  if( fd < 0 )
    return 0;

  // the shared host turns away a request without a User-Agent. HTTP/1.0: the answer then comes in one piece
  char *req = NULL;
  int len = asprintf( &req,
                      "POST %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: a5tream\r\nCache-Control: no-cache\r\n"
                      "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n\r\n%s",
                      m->path, m->host, strlen( form ), form );
  struct pollfd p = { fd, POLLOUT, 0 };
  int at = 0;
  while( len > at && poll( &p, 1, WAIT_MS ) == 1 )
    {
    ssize_t w = send( fd, req + at, (size_t)( len - at ), MSG_NOSIGNAL );
    if( w <= 0 )
      break;
    at += (int)w;
    }
  free( req );

  int got = 0;
  p.events = POLLIN;
  while( at == len && got < REPLY - 1 && poll( &p, 1, WAIT_MS ) == 1 )
    {
    ssize_t r = recv( fd, reply + got, (size_t)( REPLY - 1 - got ), 0 );
    if( r <= 0 )
      break;
    got += (int)r;
    }
  reply[got] = 0;
  close( fd );
  sscanf( reply, "HTTP/%*s %d", &status );
  return status;
  }

// add an address to a text of them, unless it is there
static void add( char *text, size_t n, const char *ip, int port )
  {
  char line[64];
  snprintf( line, sizeof line, "%s:%d\n", ip, port );
  if( ! strstr( text, line ) && strlen( text ) + strlen( line ) < n )
    strcat( text, line );
  }

// everywhere we may be reached: our own addresses, where a STUN server saw us, and where the page saw us (most home
// routers keep the port number, so ours is a good guess)
static void where( A5Meet *m, char *text, size_t n )
  {
  struct ifaddrs *all = NULL;
  char ip[INET_ADDRSTRLEN];

  pthread_mutex_lock( &m->lock );
  if( m->seen.sin_port )
    {
    inet_ntop( AF_INET, &m->seen.sin_addr, ip, sizeof ip );
    add( text, n, ip, ntohs( m->seen.sin_port ) );
    }
  if( m->web_ip[0] )
    add( text, n, m->web_ip, m->port );
  pthread_mutex_unlock( &m->lock );

  if( getifaddrs( &all ) )
    return;
  for( struct ifaddrs *i = all; i; i = i->ifa_next )
    {
    if( ! i->ifa_addr || i->ifa_addr->sa_family != AF_INET || ! ( i->ifa_flags & IFF_RUNNING ) ||
        ( i->ifa_flags & IFF_LOOPBACK ) )
      continue;
    inet_ntop( AF_INET, &( (struct sockaddr_in *)i->ifa_addr )->sin_addr, ip, sizeof ip );
    add( text, n, ip, m->port );
    }
  freeifaddrs( all );
  }

// what we post: hex of number, sealed text, proof
static void seal( A5Meet *m, char *hex )
  {
  unsigned char b[8 + PLAIN + A5SEAL_TAG];
  char *text = (char *)b + 8;
  snprintf( text, PLAIN, "%c %s\n", m->role, m->name );
  where( m, text, PLAIN );
  size_t n = strlen( text );

  if( a5seal_random( b, 8 ) )
    {
    hex[0] = 0;
    return;
    }
  a5seal_lock( m->key, asp_ld64( b ), m->id, 16, b + 8, n, b + 8 + n );
  to_hex( b, 8 + n + A5SEAL_TAG, hex );
  }

// one of the others, from its line. 0 ok
static int unseal( A5Meet *m, const char *id, const char *hex, A5MeetPeer *p )
  {
  unsigned char b[8 + PLAIN + A5SEAL_TAG + 1];
  int n = from_hex( hex, b, sizeof b - 1 );
  if( n < 8 + A5SEAL_TAG + 3 )
    return -1;
  n -= 8 + A5SEAL_TAG;
  if( a5seal_open( m->key, asp_ld64( b ), id, 16, b + 8, (size_t)n, b + 8 + n ) )
    return -1;
  b[8 + n] = 0;

  memset( p, 0, sizeof *p );
  snprintf( p->id, sizeof p->id, "%s", id );
  char *save = NULL, *line = strtok_r( (char *)b + 8, "\n", &save );
  if( ! line || sscanf( line, "%c %31s", &p->role, p->name ) != 2 )
    return -1;

  while( ( line = strtok_r( NULL, "\n", &save ) ) && p->n < A5MEET_ADDRS )
    {
    char ip[40];
    int port;
    struct sockaddr_in *a = p->at + p->n;
    if( sscanf( line, "%39[0-9.]:%d", ip, &port ) != 2 || port < 1 || port > 65535 )
      continue;
    a->sin_family = AF_INET;
    a->sin_port = htons( (unsigned short)port );
    if( inet_pton( AF_INET, ip, &a->sin_addr ) == 1 )
      p->n++;
    }
  return 0;
  }

// one visit to the page
static void visit( A5Meet *m, char *reply )
  {
  char hex[2 * ( 8 + PLAIN + A5SEAL_TAG ) + 1], form[sizeof hex + 200];
  seal( m, hex );
  snprintf( form, sizeof form, "room=%s&id=%s&blob=%s", m->room, m->id, hex );
  int status = post( m, form, reply ), n = 0;
  char *at = status == 200 ? strstr( reply, "a5meet 1 " ) : NULL;

  A5MeetPeer *peer = calloc( A5MEET_PEERS, sizeof *peer );
  char ip[40] = "", *save = NULL;
  if( at && peer )
    {
    sscanf( at, "a5meet 1 %39[0-9.]", ip );
    for( char *line = strtok_r( at, "\n", &save ); line; line = strtok_r( NULL, "\n", &save ) )
      {
      char id[17];
      int age, skip = 0;
      if( n < A5MEET_PEERS && sscanf( line, "peer %16[0-9a-f] %d %n", id, &age, &skip ) == 2 && skip &&
          ! unseal( m, id, line + skip, peer + n ) )
        n++;
      }
    }

  pthread_mutex_lock( &m->lock );
  if( at && peer )
    {
    memcpy( m->peer, peer, (size_t)n * sizeof *peer );
    m->n = n;
    snprintf( m->web_ip, sizeof m->web_ip, "%s", ip );
    snprintf( m->state, sizeof m->state, "ok, %d other%s in the room", n, n == 1 ? "" : "s" );
    }
  else if( status )
    snprintf( m->state, sizeof m->state, "the meeting page answered %d", status );
  else
    snprintf( m->state, sizeof m->state, "no answer from the meeting page" );
  pthread_mutex_unlock( &m->lock );
  free( peer );
  }

// the thread
static void *run( void *user )
  {
  A5Meet *m = user;
  char *reply = malloc( REPLY );
  int first = 1;
  while( reply )
    {
    visit( m, reply );

    pthread_mutex_lock( &m->lock );
    struct timespec t;
    clock_gettime( CLOCK_MONOTONIC, &t );
    int64_t from = t.tv_sec * (int64_t)1000 + t.tv_nsec / 1000000;
    while( ! m->stop )
      {
      // the first visit tells us our own address: go straight back and post it
      int64_t until = first ? from : from + ( m->every ? m->every : 3600000 );
      clock_gettime( CLOCK_MONOTONIC, &t );
      if( t.tv_sec * (int64_t)1000 + t.tv_nsec / 1000000 >= until )
        break;
      struct timespec w = { until / 1000, until % 1000 * 1000000 };
      pthread_cond_timedwait( &m->wake, &m->lock, &w );
      }
    first = 0;
    int stop = m->stop;
    pthread_mutex_unlock( &m->lock );
    if( stop )
      break;
    }

  if( reply )
    {
    char form[160];
    snprintf( form, sizeof form, "room=%s&id=%s&gone=1", m->room, m->id );
    post( m, form, reply );
    }
  free( reply );
  return NULL;
  }

// take the address of the page apart. 0 ok
static int page( A5Meet *m, const char *url )
  {
  if( strncmp( url, "http://", 7 ) )
    return -1;
  url += 7;
  size_t n = strcspn( url, "/" );
  if( n < 1 || n >= sizeof m->host )
    return -1;
  memcpy( m->host, url, n );
  snprintf( m->path, sizeof m->path, "%s", url[n] ? url + n : "/" );
  snprintf( m->web, sizeof m->web, "80" );
  char *colon = strchr( m->host, ':' );
  if( colon )
    {
    snprintf( m->web, sizeof m->web, "%s", colon + 1 );
    *colon = 0;
    }
  return 0;
  }

// start
A5Meet *a5meet_open( const char *url, const unsigned char key[A5SEAL_KEY], const char *id, char role, const char *name,
                     int port )
  {
  A5Meet *m = calloc( 1, sizeof *m );
  unsigned char room[32];
  if( ! m || page( m, url ) )
    {
    free( m );
    return NULL;
    }

  a5seal_sub( key, "room", "", 0, room );
  to_hex( room, 32, m->room );
  a5seal_sub( key, "meet", "", 0, m->key );
  snprintf( m->id, sizeof m->id, "%s", id );
  snprintf( m->name, sizeof m->name, "%s", name );
  m->role = role;
  m->port = port;
  m->every = 3000;
  snprintf( m->state, sizeof m->state, "asking" );

  pthread_condattr_t a;
  pthread_condattr_init( &a );
  pthread_condattr_setclock( &a, CLOCK_MONOTONIC );
  pthread_mutex_init( &m->lock, NULL );
  pthread_cond_init( &m->wake, &a );
  if( pthread_create( &m->thread, NULL, run, m ) )
    {
    free( m );
    return NULL;
    }
  return m;
  }

// how often
void a5meet_every( A5Meet *m, int every )
  {
  pthread_mutex_lock( &m->lock );
  if( m->every != every )
    pthread_cond_signal( &m->wake );
  m->every = every;
  pthread_mutex_unlock( &m->lock );
  }

// our address from outside
void a5meet_seen( A5Meet *m, const struct sockaddr_in *at )
  {
  pthread_mutex_lock( &m->lock );
  m->seen = *at;
  pthread_mutex_unlock( &m->lock );
  }

// the others
int a5meet_peers( A5Meet *m, A5MeetPeer *p, int most )
  {
  pthread_mutex_lock( &m->lock );
  int n = m->n < most ? m->n : most;
  memcpy( p, m->peer, (size_t)n * sizeof *p );
  pthread_mutex_unlock( &m->lock );
  return n;
  }

// how it goes
void a5meet_state( A5Meet *m, char *text, size_t n )
  {
  pthread_mutex_lock( &m->lock );
  snprintf( text, n, "%s", m->state );
  pthread_mutex_unlock( &m->lock );
  }

// stop
void a5meet_close( A5Meet *m )
  {
  if( ! m )
    return;
  pthread_mutex_lock( &m->lock );
  m->stop = 1;
  pthread_cond_signal( &m->wake );
  pthread_mutex_unlock( &m->lock );
  pthread_join( m->thread, NULL );
  free( m );
  }
