/* a5line: a bad network line in a box, for testing a5tream. it listens on a UDP port, passes everything on to
   another, and back, as slowly and as badly as it is told. each client gets its own way through. a developer's tool,
   not installed

     a5line PORT HOST:PORT [rate=KBIT] [rate_up=KBIT] [queue=MS] [delay=MS] [jitter=MS] [loss=PERCENT] [up=0|1]
            [AT:name=value ...]

   rate is for the way back to the client (the way the sound goes from a sender), rate_up for the way from the client,
   both in kbit/s, 0: no limit. each way has a queue of its own: longer than queue ms, and it drops packets, as a router
   does. delay, jitter, loss and up are for both ways. AT: seconds after the start when a setting
   changes, as 10:rate=300. it can also be told while it runs, by lines on stdin */
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "a5meet.h"

#define CLIENTS 32
#define HELD 20000
#define CHANGES 64

typedef struct
  {
  int64_t due;
  uint64_t order;
  int client, back, n;
  unsigned char b[1500];
  } Packet;

typedef struct
  {
  int64_t at;
  char set[40];
  } Change;

static int rate = 0, rate_up = 0, queue_ms = 300, delay = 0, jitter = 0, up = 1;
static double loss = 0;

// microseconds
static int64_t now_us( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_MONOTONIC, &t );
  return t.tv_sec * (int64_t)1000000 + t.tv_nsec / 1000;
  }

// name=value. 0 ok
static int set( const char *s )
  {
  double v;
  char name[20];
  if( sscanf( s, "%19[a-z_]=%lf", name, &v ) != 2 )
    return -1;
  if( ! strcmp( name, "rate" ) )
    rate = (int)v;
  else if( ! strcmp( name, "rate_up" ) )
    rate_up = (int)v;
  else if( ! strcmp( name, "queue" ) )
    queue_ms = (int)v;
  else if( ! strcmp( name, "delay" ) )
    delay = (int)v;
  else if( ! strcmp( name, "jitter" ) )
    jitter = (int)v;
  else if( ! strcmp( name, "loss" ) )
    loss = v;
  else if( ! strcmp( name, "up" ) )
    up = (int)v;
  else
    return -1;
  return 0;
  }

int main( int argc, char **argv )
  {
  static Packet *held[HELD];
  static Change change[CHANGES];
  struct sockaddr_in to, me, client[CLIENTS];
  int way[CLIENTS], clients = 0, n_held = 0, changes = 0, talk = 1;
  int64_t clear[2][CLIENTS] = { { 0 } }, start = now_us(), dropped = 0, passed = 0;
  uint64_t order = 0;

  if( argc < 3 || a5meet_find( argv[2], &to ) )
    {
    fprintf(
        stderr,
        "a5line PORT HOST:PORT [rate=KBIT] [rate_up=KBIT] [queue=MS] [delay=MS] [jitter=MS] [loss=PERCENT] [up=0|1] "
        "[AT:name=value ...]\n" );
    return 2;
    }
  for( int i = 3; i < argc; i++ )
    {
    char *colon = strchr( argv[i], ':' );
    if( colon && changes < CHANGES )
      {
      change[changes].at = (int64_t)( atof( argv[i] ) * 1000000 );
      snprintf( change[changes++].set, sizeof change[0].set, "%s", colon + 1 );
      }
    else if( set( argv[i] ) )
      {
      fprintf( stderr, "a5line: what is %s?\n", argv[i] );
      return 2;
      }
    }

  int front = socket( AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0 );
  memset( &me, 0, sizeof me );
  me.sin_family = AF_INET;
  me.sin_port = htons( (unsigned short)atoi( argv[1] ) );
  if( front < 0 || bind( front, (struct sockaddr *)&me, sizeof me ) )
    {
    fprintf( stderr, "a5line: cannot have port %s\n", argv[1] );
    return 2;
    }
  srand48( 1 );

  for( ;; )
    {
    struct pollfd p[CLIENTS + 2];
    p[0] = ( struct pollfd ){ front, POLLIN, 0 };
    p[1] = ( struct pollfd ){ talk ? 0 : -1, POLLIN, 0 };
    for( int i = 0; i < clients; i++ )
      p[i + 2] = ( struct pollfd ){ way[i], POLLIN, 0 };
    poll( p, (nfds_t)clients + 2, n_held ? 1 : 20 );
    int64_t now = now_us();

    for( int i = 0; i < changes; i++ )
      if( change[i].at >= 0 && now - start >= change[i].at )
        {
        fprintf( stderr, "a5line: %.1f s: %s%s\n", (double)( now - start ) / 1e6, change[i].set,
                 set( change[i].set ) ? " (not understood)" : "" );
        change[i].at = -1;
        }

    if( talk && p[1].revents )
      {
      char b[400];
      ssize_t n = read( 0, b, sizeof b - 1 );
      if( n <= 0 )
        talk = 0;
      else
        {
        b[n] = 0;
        for( char *w = strtok( b, " \n" ); w; w = strtok( NULL, " \n" ) )
          fprintf( stderr, "a5line: %s%s\n", w, set( w ) ? " (not understood)" : "" );
        }
      }

    // take in what has come, from both sides
    for( int side = -1; side < clients; side++ )
      for( ;; )
        {
        Packet *k = malloc( sizeof *k );
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        ssize_t n =
            k ? recvfrom( side < 0 ? front : way[side], k->b, sizeof k->b, 0, (struct sockaddr *)&from, &len ) : -1;
        if( n < 0 )
          {
          free( k );
          break;
          }
        k->n = (int)n;
        k->back = side >= 0;
        k->client = side;

        if( side < 0 )
          {
          int c;
          for( c = 0; c < clients; c++ )
            if( client[c].sin_port == from.sin_port && client[c].sin_addr.s_addr == from.sin_addr.s_addr )
              break;
          if( c == CLIENTS )
            {
            free( k );
            continue;
            }
          if( c == clients )
            {
            client[c] = from;
            way[c] = socket( AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0 );
            if( way[c] < 0 || connect( way[c], (struct sockaddr *)&to, sizeof to ) )
              return 2;
            clients++;
            }
          k->client = c;
          }

        k->due = now + delay * (int64_t)1000 + (int64_t)( drand48() * jitter * 1000 );
        k->order = order++;
        int drop = ! up || drand48() * 100 < loss || n_held == HELD;
        int most = k->back ? rate : rate_up;
        if( most && ! drop )
          {
          int64_t *c = clear[k->back] + k->client;
          if( *c < now )
            *c = now;
          if( *c - now > queue_ms * (int64_t)1000 )
            drop = 1;
          else
            {
            *c += ( k->n + 28 ) * (int64_t)8000 / most;
            k->due += *c - now;
            }
          }
        if( drop )
          {
          dropped++;
          free( k );
          continue;
          }
        held[n_held++] = k;
        }

    // let go what is due, the earliest first
    for( ;; )
      {
      int best = -1;
      for( int i = 0; i < n_held; i++ )
        if( held[i]->due <= now && ( best < 0 || held[i]->due < held[best]->due ||
                                     ( held[i]->due == held[best]->due && held[i]->order < held[best]->order ) ) )
          best = i;
      if( best < 0 )
        break;
      Packet *k = held[best];
      held[best] = held[--n_held];
      if( k->back )
        sendto( front, k->b, (size_t)k->n, 0, (struct sockaddr *)( client + k->client ), sizeof client[0] );
      else
        send( way[k->client], k->b, (size_t)k->n, 0 );
      free( k );
      passed++;
      }
    }
  }
