#include <stdlib.h>
#include <time.h>
#include <pthread.h>
#include "scribe.h"

struct AspScribe
  {
  pthread_t th;
  pthread_mutex_t mu;
  pthread_cond_t work, done;
  AspItem *head, *tail;
  int64_t given, written; /* numbers of the last item given and the last written */
  int stop;
  void ( *write )( void *u, AspItem *list );
  void *u;
  };

// for tests: be slow, as a busy card is, by the milliseconds named in ASP_SCRIBE_PAUSE_MS
static void be_slow( void )
  {
  const char *v = getenv( "ASP_SCRIBE_PAUSE_MS" );
  int ms = v ? atoi( v ) : 0;

  if( ms > 0 )
    {
    struct timespec t = { ms / 1000, ( ms % 1000 ) * 1000000L };
    nanosleep( &t, NULL );
    }
  }

// the thread: take all there is, write it, say so
static void *scribe_main( void *arg )
  {
  AspScribe *k = arg;

  pthread_mutex_lock( &k->mu );
  for( ;; )
    {
    while( ! k->head && ! k->stop )
      pthread_cond_wait( &k->work, &k->mu );
    if( ! k->head )
      break;

    AspItem *list = k->head;
    int64_t last = k->tail->serial;
    k->head = k->tail = NULL;
    pthread_mutex_unlock( &k->mu );

    be_slow();
    k->write( k->u, list );

    pthread_mutex_lock( &k->mu );
    k->written = last;
    pthread_cond_broadcast( &k->done );
    }
  pthread_mutex_unlock( &k->mu );
  return NULL;
  }

// start the thread
AspScribe *asp_scribe_start( void ( *write )( void *u, AspItem *list ), void *u )
  {
  AspScribe *k = calloc( 1, sizeof *k );
  if( ! k )
    return NULL;

  pthread_mutex_init( &k->mu, NULL );
  pthread_cond_init( &k->work, NULL );
  pthread_cond_init( &k->done, NULL );
  k->write = write;
  k->u = u;

  if( pthread_create( &k->th, NULL, scribe_main, k ) )
    {
    free( k );
    return NULL;
    }
  return k;
  }

// put an item at the end of the queue
int64_t asp_scribe_put( AspScribe *k, AspItem *it )
  {
  it->next = NULL;

  pthread_mutex_lock( &k->mu );
  int64_t n = it->serial = ++k->given;
  if( k->tail )
    k->tail->next = it;
  else
    k->head = it;
  k->tail = it;
  pthread_cond_signal( &k->work );
  pthread_mutex_unlock( &k->mu );
  return n;
  }

// how far it has got
int64_t asp_scribe_written( AspScribe *k )
  {
  pthread_mutex_lock( &k->mu );
  int64_t n = k->written;
  pthread_mutex_unlock( &k->mu );
  return n;
  }

// wait until it has got that far
void asp_scribe_wait( AspScribe *k, int64_t serial )
  {
  pthread_mutex_lock( &k->mu );
  while( k->written < serial )
    pthread_cond_wait( &k->done, &k->mu );
  pthread_mutex_unlock( &k->mu );
  }

// finish and free
void asp_scribe_stop( AspScribe *k )
  {
  if( ! k )
    return;

  pthread_mutex_lock( &k->mu );
  k->stop = 1;
  pthread_cond_signal( &k->work );
  pthread_mutex_unlock( &k->mu );
  pthread_join( k->th, NULL );

  pthread_cond_destroy( &k->work );
  pthread_cond_destroy( &k->done );
  pthread_mutex_destroy( &k->mu );
  free( k );
  }
