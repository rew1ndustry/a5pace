#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "reader.h"

/* one visit, done ahead */
typedef struct
  {
  int32_t *pcm;
  A5Add add;
  int rc;
  } Visit;

struct AspAhead
  {
  AspAhead *next;
  AspReader *r;
  AspJob *job;
  int64_t loop;
  uint32_t k, chips; /* the chip the thread visits next */
  Visit v[ASP_AHEAD]; /* a ring: n ready, the oldest at first */
  int first, n;
  int ended; /* the last visit has been read, or one failed */
  int busy; /* the thread is reading for it now, without the lock */
  int wanted; /* the loop is waiting for it */
  };

struct AspReader
  {
  pthread_t th;
  pthread_mutex_t mu;
  pthread_cond_t work, done;
  AspAhead *list;
  int rest, stop;
  };

// the job to read for next: one that is waited for, else the one with the least ready. NULL if there is nothing to do
static AspAhead *pick( AspReader *r )
  {
  AspAhead *best = NULL;

  for( AspAhead *a = r->list; a; a = a->next )
    {
    if( a->ended || a->n == ASP_AHEAD )
      continue;
    if( a->wanted )
      return a;
    if( ! r->rest && ( ! best || a->n < best->n ) )
      best = a;
    }
  return best;
  }

// do the job's next visit; the lock is not held
static void visit( AspAhead *a, Visit *v )
  {
  memset( &v->add, 0, sizeof v->add );
  v->rc = 0;
  if( asp_job_wants( a->job, a->loop, a->k ) )
    v->rc = asp_job_cell( a->job, a->loop, a->k, v->pcm, 2 * ASP_TICK, &v->add, NULL );
  a->k = ( a->k + 1 ) % a->chips;
  }

// the thread: read whatever is to be read, else sleep
static void *reader_main( void *u )
  {
  AspReader *r = u;

  pthread_mutex_lock( &r->mu );
  while( ! r->stop )
    {
    AspAhead *a = pick( r );
    if( ! a )
      {
      pthread_cond_wait( &r->work, &r->mu );
      continue;
      }

    Visit *v = &a->v[( a->first + a->n ) % ASP_AHEAD];
    a->busy = 1;
    pthread_mutex_unlock( &r->mu );

    visit( a, v );

    pthread_mutex_lock( &r->mu );
    a->busy = 0;
    a->ended = v->rc != 0;
    a->n++;
    pthread_cond_broadcast( &r->done );
    }
  pthread_mutex_unlock( &r->mu );
  return NULL;
  }

// start the thread
AspReader *asp_reader_start( void )
  {
  AspReader *r = calloc( 1, sizeof *r );
  if( ! r )
    return NULL;

  pthread_mutex_init( &r->mu, NULL );
  pthread_cond_init( &r->work, NULL );
  pthread_cond_init( &r->done, NULL );
  if( pthread_create( &r->th, NULL, reader_main, r ) )
    {
    free( r );
    return NULL;
    }
  return r;
  }

// end the thread
void asp_reader_stop( AspReader *r )
  {
  if( ! r )
    return;

  pthread_mutex_lock( &r->mu );
  r->stop = 1;
  pthread_cond_signal( &r->work );
  pthread_mutex_unlock( &r->mu );
  pthread_join( r->th, NULL );

  pthread_cond_destroy( &r->work );
  pthread_cond_destroy( &r->done );
  pthread_mutex_destroy( &r->mu );
  free( r );
  }

// a tick has begun, or is over
void asp_reader_rest( AspReader *r, int rest )
  {
  if( ! r )
    return;

  pthread_mutex_lock( &r->mu );
  r->rest = rest;
  if( ! rest )
    pthread_cond_signal( &r->work );
  pthread_mutex_unlock( &r->mu );
  }

// free what a job's visits are kept in, not the job
static void ahead_free( AspAhead *a )
  {
  for( int i = 0; i < ASP_AHEAD; i++ )
    free( a->v[i].pcm );
  free( a );
  }

// hand a job over
AspAhead *asp_ahead_open( AspReader *r, AspJob *j, int64_t loop, uint32_t k )
  {
  AspAhead *a = r ? calloc( 1, sizeof *a ) : NULL;
  if( ! a )
    return NULL;

  a->r = r;
  a->job = j;
  a->loop = loop;
  a->k = k;
  a->chips = (uint32_t)( ( loop + ASP_TICK - 1 ) / ASP_TICK );
  for( int i = 0; i < ASP_AHEAD; i++ )
    if( ! ( a->v[i].pcm = malloc( 2 * ASP_TICK * sizeof( int32_t ) ) ) )
      {
      ahead_free( a );
      return NULL;
      }

  pthread_mutex_lock( &r->mu );
  a->next = r->list;
  r->list = a;
  if( ! r->rest )
    pthread_cond_signal( &r->work );
  pthread_mutex_unlock( &r->mu );
  return a;
  }

// give the loop the next visit
int asp_ahead_next( AspAhead *a, int32_t *pcm, A5Add *add )
  {
  AspReader *r = a->r;

  pthread_mutex_lock( &r->mu );
  while( ! a->n )
    {
    a->wanted = 1;
    pthread_cond_signal( &r->work );
    pthread_cond_wait( &r->done, &r->mu );
    }
  a->wanted = 0;
  Visit *v = &a->v[a->first];
  pthread_mutex_unlock( &r->mu );

  /* the thread does not touch a visit that is ready */
  *add = v->add;
  if( v->rc >= 0 && add->n > 0 )
    {
    memcpy( pcm, v->pcm, (size_t)add->n * (size_t)add->ch * sizeof *pcm );
    add->pcm = pcm;
    }
  int rc = v->rc;

  pthread_mutex_lock( &r->mu );
  a->first = ( a->first + 1 ) % ASP_AHEAD;
  a->n--;
  if( ! r->rest )
    pthread_cond_signal( &r->work );
  pthread_mutex_unlock( &r->mu );
  return rc;
  }

// take a job off the list, once the thread is not reading for it
void asp_ahead_close( AspAhead *a )
  {
  if( ! a )
    return;

  AspReader *r = a->r;
  pthread_mutex_lock( &r->mu );
  while( a->busy )
    pthread_cond_wait( &r->done, &r->mu );
  AspAhead **p = &r->list;
  while( *p != a )
    p = &( *p )->next;
  *p = a->next;
  pthread_mutex_unlock( &r->mu );

  asp_job_free( a->job );
  ahead_free( a );
  }
