/* what a two-way a5tream does with its store, see a5fill.h.

   two threads here do all that may wait for the disk. the asker opens the other side's runs, and looks for what is
   missing in them. the worker makes the packets that the other side asked for. the network's thread only queues into
   the store, and passes bodies in and out under `m`, which is never held while the disk is waited for */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "a5fill.h"
#include "a5net.h"
#include "a5pack.h"
#include "plat.h"

#define QUEUE 18000 /* blocks that may wait for the disk: a minute of sound */
#define RUNS_MOST 2000 /* runs of one side */
#define RUNS_TOLD 64 /* in one packet */
#define SPANS 180 /* in one WANT */
#define BATCH 3000 /* blocks in one WANT: ten seconds of sound */
#define GONE 64 /* spans in one DONE */
#define GONE_MOST 512 /* kept for a run */
#define OUT 64 /* packets ready to go */
#define RUNS_EVERY 500 /* ms */
#define SETTLE 50 /* ms after DONE, for what it overtook */
#define TURN_MS 10 /* how often the thread looks round */

typedef struct
  {
  uint32_t first, n;
  } Gone;

/* a run of the other side. they are never taken out, so a place in the list stays good. `at` and the gone are the
   asker's */
typedef struct
  {
  unsigned char who[16], run[8];
  A5KeepRun *r;
  uint32_t blocks, at; /* blocks it has there, and the first that may still be missing here */
  int closed, tried;
  Gone *gone; /* blocks that the other side does not have either */
  int gones;
  } Theirs;

typedef struct
  {
  size_t n;
  unsigned char b[A5F_BODY];
  } Body;

struct A5Fill
  {
  A5Keep *keep;
  unsigned char me[16], run[8];
  A5KeepRun *mine;
  A5KeepName *old; /* my older runs, and the blocks of each */
  uint32_t *old_blocks;
  int olds, told;
  uint32_t blocks;
  int ended;

  pthread_mutex_t m;
  pthread_cond_t wake;
  pthread_t work, asks;
  int stop;

  /* the other side: the player, and its run of now */
  unsigned char who[16], live[8];
  int with, who_known, other_flags, other_runs;
  int64_t past;
  Theirs *their;
  int theirs, full;
  int finishing, goal_known; /* to finish: the blocks of the other's run of now when first told are the goal */
  uint32_t goal;
  uint32_t upto;              /* of the other's run of now, all before this is here whole */
  int older;                  /* and all of its older runs */
  uint32_t other_upto;        /* and what it last said of ours */
  int other_said;             /* it has said so at least once */
  unsigned news; /* counts what we are told of the other side's runs, so that `full` is never said of an older state */

  /* what we ask for */
  uint32_t batch;
  int asking, done;
  int64_t done_at, heard_at, want_at;
  Body want, done_body;

  /* what we are asked for */
  uint32_t job;
  int busy;
  unsigned char job_run[8];
  A5KeepSpan job_span[SPANS];
  int job_spans;
  Body last_done;
  int say_done;

  Body *out;
  int out_from, out_n;
  int64_t runs_at;
  int64_t asked, sent;
  };

// the id of this player in this store: made once
static int who_am_i( const char *dir, unsigned char me[16] )
  {
  char path[1100];
  snprintf( path, sizeof path, "%s/me", dir );
  int fd = open( path, O_RDONLY | O_CLOEXEC );
  if( fd >= 0 )
    {
    ssize_t n = read( fd, me, 16 );
    close( fd );
    if( n == 16 )
      return 0;
    errno = EINVAL;
    return -1;
    }

  if( a5seal_random( me, 16 ) )
    return -1;
  fd = open( path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666 );
  if( fd < 0 )
    return -1;
  int bad = write( fd, me, 16 ) != 16 || fsync( fd );
  close( fd );
  if( bad )
    unlink( path );
  return bad ? -1 : 0;
  }

// my older runs: those that were cut off end where they were cut
static int old_runs( A5Fill *f )
  {
  int n = a5keep_runs( f->keep, NULL, 0 );
  A5KeepName *all = malloc( (size_t)( n + 1 ) * sizeof *all );
  f->old = malloc( (size_t)( n + 1 ) * sizeof *f->old );
  f->old_blocks = malloc( (size_t)( n + 1 ) * sizeof *f->old_blocks );
  if( ! all || ! f->old || ! f->old_blocks )
    {
    free( all );
    return -1;
    }

  int have = a5keep_runs( f->keep, all, n );
  for( int i = 0; i < have && i < n && f->olds < RUNS_MOST; i++ )
    {
    if( memcmp( all[i].who, f->me, 16 ) )
      continue;
    A5KeepRun *r = a5keep_run( f->keep, all + i, 0 );
    if( ! r )
      continue;
    A5KeepCount c = a5keep_count( r );
    if( ! c.closed )
      a5keep_end( r, c.blocks );
    f->old[f->olds] = all[i];
    f->old_blocks[f->olds++] = c.blocks;
    }
  free( all );
  return 0;
  }

/* ------------------------------------------------------------------ what we lack */

// a run of the other side, and a place for it if it is new. m is held
static Theirs *theirs( A5Fill *f, const unsigned char run[8] )
  {
  for( int i = 0; i < f->theirs; i++ )
    if( ! memcmp( f->their[i].run, run, 8 ) && ! memcmp( f->their[i].who, f->who, 16 ) )
      return f->their + i;
  if( f->theirs == RUNS_MOST )
    return NULL;
  Theirs *t = f->their + f->theirs++;
  memset( t, 0, sizeof *t );
  memcpy( t->who, f->who, 16 );
  memcpy( t->run, run, 8 );
  return t;
  }

// open the runs we have been told of. returns 1 if all of them are open
static int open_theirs( A5Fill *f )
  {
  int all = 1;
  pthread_mutex_lock( &f->m );
  for( int i = 0; i < f->theirs && f->who_known; i++ )
    {
    Theirs *t = f->their + i;
    if( ! t->r && ! t->tried )
      {
      A5KeepName name;
      memcpy( name.who, t->who, 16 );
      memcpy( name.run, t->run, 8 );
      pthread_mutex_unlock( &f->m );
      A5KeepRun *r = a5keep_run( f->keep, &name, 1 );
      if( ! r )
        say( "cannot keep a run of the other side: %s", strerror( errno ) );
      pthread_mutex_lock( &f->m );
      t->r = r;
      t->tried = 1;
      }
    if( ! t->r )
      {
      all = 0;
      continue;
      }

    // the other side may have lost the end of it, and we not: what we have, we keep
    if( t->closed == 1 )
      {
      A5KeepCount c = a5keep_count( t->r );
      if( ! c.closed )
        a5keep_end( t->r, c.blocks > t->blocks ? c.blocks : t->blocks );
      t->closed = 2;
      }
    }
  pthread_mutex_unlock( &f->m );
  return all;
  }

// leave out of a span what the other side does not have. returns 0 if nothing is left of it from `at` on
static int still_there( const Theirs *t, A5KeepSpan *s )
  {
  for( int again = 1; again && s->n; )
    {
    again = 0;
    for( int i = 0; i < t->gones && s->n; i++ )
      {
      const Gone *g = t->gone + i;
      if( s->first >= g->first && s->first < g->first + g->n )
        {
        uint32_t cut = g->first + g->n - s->first;
        cut = cut < s->n ? cut : s->n;
        s->first += cut;
        s->n -= cut;
        again = 1;
        }
      else if( g->first > s->first && g->first < s->first + s->n )
        s->n = g->first - s->first;
      }
    }
  return s->n > 0;
  }

// what is missing of a run before `limit`, as a WANT. returns the number of blocks. only this thread uses t->at
static uint32_t look( A5Fill *f, Theirs *t, uint32_t limit, Body *w )
  {
  A5KeepSpan s[SPANS];
  uint32_t at = t->at, sum = 0, first = limit;
  int n = 0;
  unsigned char *p = w->b + 14;
  while( at < limit && n < SPANS && sum < BATCH )
    {
    int got = a5keep_lacks( t->r, at, limit, s, SPANS );
    if( ! got )
      break;
    for( int i = 0; i < got && n < SPANS && sum < BATCH; i++ )
      {
      uint32_t end = s[i].first + s[i].n;
      while( s[i].n && n < SPANS && sum < BATCH )
        {
        if( ! still_there( t, s + i ) )
          break;
        uint32_t k = s[i].n < BATCH - sum ? s[i].n : BATCH - sum;
        if( ! n )
          first = s[i].first;
        asp_st32( p, s[i].first );
        p[4] = (unsigned char)k;
        p[5] = (unsigned char)( k >> 8 );
        p[6] = (unsigned char)s[i].level;
        p += 7;
        n++;
        sum += k;
        s[i].first += k;
        s[i].n = end - s[i].first;
        }
      at = end;
      }
    }

  // all before the first that is missing is here for good
  t->at = first;
  if( ! n )
    return 0;
  w->b[0] = WANT;
  asp_st32( w->b + 1, f->batch + 1 );
  memcpy( w->b + 5, t->run, 8 );
  w->b[13] = (unsigned char)n;
  w->n = (size_t)( p - w->b );
  return sum;
  }

// what the other side said it does not have either
static void note_gone( A5Fill *f )
  {
  Theirs *t = NULL;
  for( int i = 0; i < f->theirs; i++ )
    if( ! memcmp( f->their[i].run, f->want.b + 5, 8 ) )
      t = f->their + i;
  const unsigned char *p = f->done_body.b + 6;
  for( int i = 0; t && i < f->done_body.b[5]; i++, p += 6 )
    {
    if( ! t->gone && ! ( t->gone = malloc( GONE_MOST * sizeof *t->gone ) ) )
      return;
    if( t->gones == GONE_MOST )
      return;
    t->gone[t->gones].first = asp_ld32( p );
    t->gone[t->gones++].n = (uint32_t)( p[4] | p[5] << 8 );
    }
  }

// up to where a run is due. a run of now is due as far as it has been played or, to finish, as far as it went when
// first heard of. m is held
static uint32_t due_end( A5Fill *f, const Theirs *t )
  {
  uint32_t end = t->blocks;
  if( memcmp( t->run, f->live, 8 ) || f->other_flags & 1 )
    return end;
  if( f->finishing )
    return f->goal < end ? f->goal : end;
  return f->past < 0 ? 0 : f->past < end ? (uint32_t)f->past : end;
  }

// the next batch to ask for, when the last is done
static void ask( A5Fill *f, int all_open )
  {
  pthread_mutex_lock( &f->m );
  if( f->asking && f->done && now_ms() - f->done_at > SETTLE )
    {
    note_gone( f );
    f->asking = 0;
    }
  int go = f->with && f->who_known && ! f->asking, n = f->theirs;
  unsigned news = f->news;
  unsigned char who[16];
  memcpy( who, f->who, 16 );
  pthread_mutex_unlock( &f->m );
  if( ! go )
    return;

  // what has come must be in the store before we look: a read waits for that
  int32_t pcm[A5K_BLOCK * A5K_CH];
  a5keep_get( f->mine, 0, 1, pcm, NULL, NULL );

  // how far the other's sound is here whole: told to it, so that it knows what it need not doubt
  int older = 0, older_missing = 0;
  uint32_t upto = 0;
  for( int i = 0; i < n; i++ )
    {
    Theirs *t = f->their + i;
    if( ! t->r || memcmp( t->who, who, 16 ) )
      continue;
    pthread_mutex_lock( &f->m );
    uint32_t limit = due_end( f, t );
    int live = ! memcmp( t->run, f->live, 8 );
    pthread_mutex_unlock( &f->m );
    Body unused;
    int lacking = look( f, t, limit, &unused ) > 0;
    if( live )
      upto = t->at;
    else
      {
      older++;
      older_missing |= lacking;
      }
    }
  pthread_mutex_lock( &f->m );
  if( news == f->news )
    {
    f->upto = upto;
    f->older = all_open && older >= f->other_runs && ! older_missing;
    }
  pthread_mutex_unlock( &f->m );

  int known = 0, missing = 0;
  for( int i = 0; i < n && ! missing; i++ )
    {
    Theirs *t = f->their + i;
    if( ! t->r || memcmp( t->who, who, 16 ) )
      continue;
    pthread_mutex_lock( &f->m );
    uint32_t limit = due_end( f, t );
    int live = ! memcmp( t->run, f->live, 8 );
    pthread_mutex_unlock( &f->m );
    known += ! live;

    Body w;
    if( ! look( f, t, limit, &w ) )
      continue;
    missing = 1;
    pthread_mutex_lock( &f->m );
    // the other side may have become another meanwhile
    if( f->with && ! memcmp( who, f->who, 16 ) )
      {
      f->batch++;
      f->want = w;
      f->asking = 1;
      f->done = 0;
      f->want_at = 0;
      f->heard_at = now_ms();
      f->asked++;
      }
    pthread_mutex_unlock( &f->m );
    }

  pthread_mutex_lock( &f->m );
  f->full = ! missing && all_open && known >= f->other_runs && news == f->news;
  pthread_mutex_unlock( &f->m );
  }

/* ------------------------------------------------------------------ what the other side lacks */

// put a packet with those that are ready. waits while there are too many. 0 ok, -1 the job is no longer wanted
static int ready( A5Fill *f, uint32_t job, const Body *b )
  {
  pthread_mutex_lock( &f->m );
  while( f->out_n == OUT && ! f->stop && f->job == job && f->with )
    pthread_cond_wait( &f->wake, &f->m );
  int good = ! f->stop && f->job == job && f->with;
  if( good )
    {
    f->out[( f->out_from + f->out_n++ ) % OUT] = *b;
    f->sent++;
    }
  pthread_mutex_unlock( &f->m );
  return good ? 0 : -1;
  }

// blocks that are not in our own store either
static void no_such( Body *done, uint32_t first, uint32_t n )
  {
  int k = done->b[5];
  unsigned char *p = done->b + 6 + 6 * k;
  if( k && asp_ld32( p - 6 ) + ( p[-2] | p[-1] << 8 ) == first && ( p[-2] | p[-1] << 8 ) + n < 65536 )
    {
    n += (uint32_t)( p[-2] | p[-1] << 8 );
    p[-2] = (unsigned char)n;
    p[-1] = (unsigned char)( n >> 8 );
    return;
    }
  if( k == GONE )
    return;
  asp_st32( p, first );
  p[4] = (unsigned char)n;
  p[5] = (unsigned char)( n >> 8 );
  done->b[5]++;
  done->n = (size_t)( p + 6 - done->b );
  }

// the packets for one span. 0 ok, -1 the job is no longer wanted
static int answer( A5Fill *f, uint32_t job, A5KeepRun *r, const unsigned char run[8], A5KeepSpan s, Body *done )
  {
  int32_t pcm[A5K_MOST * A5K_BLOCK * A5K_CH];
  int level[A5K_MOST];
  uint32_t crc[A5K_MOST];
  while( s.n )
    {
    int n = s.n < A5K_MOST ? (int)s.n : A5K_MOST;
    if( a5keep_get( r, s.first, n, pcm, level, crc ) )
      memset( level, A5K_NONE, sizeof level );

    for( int i = 0; i < n; )
      {
      if( level[i] )
        {
        no_such( done, s.first + (uint32_t)i++, 1 );
        continue;
        }
      int k = 1;
      while( i + k < n && ! level[i + k] )
        k++;

      Body b;
      const int32_t *from = pcm + i * A5K_BLOCK * A5K_CH;
      memset( b.b, 0, A5F_HEAD );
      asp_st32( b.b + 4, s.first + (uint32_t)i );
      memcpy( b.b + A5F_HEAD, run, 8 );
      unsigned char *p = b.b + A5F_HEAD + 8;
      size_t len;
      if( s.level == A5K_NONE )
        {
        int took;
        len = a5pack_sound( from, k, 0, p, &took );
        if( ! len )
          return 0;
        k = took;
        b.b[0] = FILL;
        }
      else
        {
        int fit = (int)( A5PACK_ROOM / ( A5PACK_LOW( 1, s.level ) + 4 ) );
        k = k < fit ? k : fit;
        for( int c = 0; c < k; c++, p += 4 )
          asp_st32( p, crc[i + c] );
        len = a5pack_low( from, k, s.level, 0, p );
        b.b[0] = LOW;
        b.b[1] = (unsigned char)s.level;
        }
      b.b[2] = (unsigned char)k;
      b.n = (size_t)( p - b.b ) + len;
      if( ready( f, job, &b ) )
        return -1;
      i += k;
      }
    s.first += (uint32_t)n;
    s.n -= (uint32_t)n;
    }
  return 0;
  }

// the batch the other side asked for, if there is one
static void serve( A5Fill *f )
  {
  pthread_mutex_lock( &f->m );
  if( ! f->busy )
    {
    pthread_mutex_unlock( &f->m );
    return;
    }
  uint32_t job = f->job;
  int n = f->job_spans;
  A5KeepSpan s[SPANS];
  A5KeepName name;
  memcpy( s, f->job_span, sizeof s );
  memcpy( name.run, f->job_run, 8 );
  memcpy( name.who, f->me, 16 );
  pthread_mutex_unlock( &f->m );

  A5KeepRun *r = a5keep_run( f->keep, &name, 0 );
  Body done;
  done.b[0] = DONE;
  asp_st32( done.b + 1, job );
  done.b[5] = 0;
  done.n = 6;
  for( int i = 0; i < n; i++ )
    if( ! r )
      no_such( &done, s[i].first, s[i].n );
    else if( answer( f, job, r, name.run, s[i], &done ) )
      break;

  pthread_mutex_lock( &f->m );
  if( f->job == job )
    {
    f->busy = 0;
    f->last_done = done;
    f->say_done = 1;
    }
  pthread_mutex_unlock( &f->m );
  }

// the thread that reads the store. asking and answering take turns
static void *worker( void *user )
  {
  A5Fill *f = user;
  for( ;; )
    {
    pthread_mutex_lock( &f->m );
    int stop = f->stop;
    if( ! stop && ! f->busy )
      {
      struct timespec t;
      clock_gettime( CLOCK_REALTIME, &t );
      t.tv_nsec += TURN_MS * 1000000;
      if( t.tv_nsec >= 1000000000 )
        {
        t.tv_sec++;
        t.tv_nsec -= 1000000000;
        }
      pthread_cond_timedwait( &f->wake, &f->m, &t );
      }
    pthread_mutex_unlock( &f->m );
    if( stop )
      return NULL;
    serve( f );
    }
  }

// the thread that asks. it is not the one that answers, which waits for the line
static void *asker( void *user )
  {
  A5Fill *f = user;
  for( ;; )
    {
    pthread_mutex_lock( &f->m );
    int stop = f->stop;
    pthread_mutex_unlock( &f->m );
    if( stop )
      return NULL;
    ask( f, open_theirs( f ) );
    struct timespec t = { 0, TURN_MS * 1000000 };
    nanosleep( &t, NULL );
    }
  }

/* ------------------------------------------------------------------ from and to the network's thread */

// open
A5Fill *a5fill_open( const char *dir, const unsigned char run[8] )
  {
  A5Fill *f = calloc( 1, sizeof *f );
  int err = ENOMEM;
  if( ! f )
    return NULL;
  f->past = -1;
  f->their = calloc( RUNS_MOST, sizeof *f->their );
  f->out = malloc( OUT * sizeof *f->out );
  memcpy( f->run, run, 8 );
  if( ! f->their || ! f->out )
    goto fail;

  f->keep = a5keep_open( dir, QUEUE );
  if( ! f->keep || who_am_i( dir, f->me ) || old_runs( f ) )
    {
    err = errno;
    goto fail;
    }
  A5KeepName name;
  memcpy( name.who, f->me, 16 );
  memcpy( name.run, run, 8 );
  f->mine = a5keep_run( f->keep, &name, 1 );
  if( ! f->mine )
    {
    err = errno;
    goto fail;
    }

  pthread_mutex_init( &f->m, NULL );
  pthread_cond_init( &f->wake, NULL );
  if( ( err = pthread_create( &f->work, NULL, worker, f ) ) )
    goto fail;
  if( ( err = pthread_create( &f->asks, NULL, asker, f ) ) )
    {
    f->stop = 1;
    pthread_join( f->work, NULL );
    goto fail;
    }
  return f;

fail:
  a5keep_close( f->keep );
  free( f->their );
  free( f->out );
  free( f->old );
  free( f->old_blocks );
  free( f );
  errno = err;
  return NULL;
  }

// close
void a5fill_close( A5Fill *f )
  {
  if( ! f )
    return;
  pthread_mutex_lock( &f->m );
  f->stop = 1;
  pthread_cond_broadcast( &f->wake );
  pthread_mutex_unlock( &f->m );
  pthread_join( f->work, NULL );
  pthread_join( f->asks, NULL );

  a5fill_ended( f );
  a5keep_close( f->keep );
  for( int i = 0; i < f->theirs; i++ )
    free( f->their[i].gone );
  pthread_mutex_destroy( &f->m );
  pthread_cond_destroy( &f->wake );
  free( f->their );
  free( f->out );
  free( f->old );
  free( f->old_blocks );
  free( f );
  }

// my own sound, whole
int a5fill_mine( A5Fill *f, uint32_t first, int n, const int32_t *pcm )
  {
  f->blocks = first + (uint32_t)n;
  return a5keep_put( f->mine, first, n, 0, pcm );
  }

// my input has ended
void a5fill_ended( A5Fill *f )
  {
  if( f->ended )
    return;
  f->ended = 1;
  f->runs_at = 0;
  a5keep_end( f->mine, f->blocks );
  }

// live sound of the other side. until its run is open here it is passed over, and comes again as missing
void a5fill_heard( A5Fill *f, const unsigned char run[8], uint32_t first, int n, int level, const int32_t *pcm )
  {
  pthread_mutex_lock( &f->m );
  A5KeepRun *r = NULL;
  for( int i = 0; i < f->theirs && f->who_known; i++ )
    if( ! memcmp( f->their[i].run, run, 8 ) && ! memcmp( f->their[i].who, f->who, 16 ) )
      r = f->their[i].r;
  pthread_mutex_unlock( &f->m );
  if( r )
    a5keep_put( r, first, n, level, pcm );
  }

// with whom we are: another program than before begins anew
void a5fill_with( A5Fill *f, const unsigned char run[8] )
  {
  pthread_mutex_lock( &f->m );
  if( ! f->with || memcmp( f->live, run, 8 ) )
    {
    memcpy( f->live, run, 8 );
    f->with = 1;
    f->who_known = f->other_flags = f->other_runs = f->full = 0;
    f->goal_known = f->other_said = 0;
    f->goal = f->upto = f->other_upto = 0;
    f->older = 0;
    f->news++;
    f->past = -1;
    f->asking = f->done = 0;
    f->job = 0;
    f->busy = f->say_done = f->out_n = 0;
    f->runs_at = 0;
    pthread_cond_broadcast( &f->wake );
    }
  pthread_mutex_unlock( &f->m );
  }

// live sound before this block has had its time
void a5fill_past( A5Fill *f, int64_t block )
  {
  pthread_mutex_lock( &f->m );
  f->past = block;
  pthread_mutex_unlock( &f->m );
  }

// the runs the other side has. m is held
static void on_runs( A5Fill *f, const unsigned char *b, size_t n )
  {
  if( n < 25 || n < 25 + (size_t)b[24] * 12 )
    return;
  if( ! memcmp( b + 1, f->me, 16 ) )
    {
    if( ! f->who_known )
      say( "the other side has a copy of this store: one of the two needs a new folder" );
    f->who_known = 0;
    return;
    }
  memcpy( f->who, b + 1, 16 );
  if( ( b[17] ^ f->other_flags ) & 1 || ! f->who_known || f->other_runs != ( b[22] | b[23] << 8 ) )
    {
    f->news++;
    f->full = 0;
    }
  f->other_flags = b[17];
  f->other_runs = b[22] | b[23] << 8;
  Theirs *t = theirs( f, f->live );
  if( t )
    {
    t->blocks = asp_ld32( b + 18 );
    if( b[17] & 1 && ! t->closed )
      t->closed = 1;
    }
  for( int i = 0; i < b[24]; i++ )
    if( ( t = theirs( f, b + 25 + 12 * i ) ) )
      {
      t->blocks = asp_ld32( b + 33 + 12 * i );
      if( ! t->closed )
        t->closed = 1;
      }
  if( ! f->goal_known )
    {
    f->goal = asp_ld32( b + 18 );
    f->goal_known = 1;
    }
  size_t more = 25 + 12 * (size_t)b[24];
  if( n >= more + 4 )
    {
    uint32_t upto = asp_ld32( b + more );
    if( upto > f->other_upto )
      f->other_upto = upto;
    f->other_said |= b[17] >> 2 & 1;
    }
  f->who_known = 1;
  }

// what the other side asks for. m is held
static void on_want( A5Fill *f, const unsigned char *b, size_t n )
  {
  if( n < 14 || n < 14 + (size_t)b[13] * 7 || b[13] > SPANS )
    return;
  uint32_t batch = asp_ld32( b + 1 );
  if( batch == f->job )
    {
    f->say_done = ! f->busy;
    return;
    }
  f->job = batch;
  memcpy( f->job_run, b + 5, 8 );
  f->job_spans = 0;
  for( int i = 0; i < b[13]; i++ )
    {
    const unsigned char *p = b + 14 + 7 * i;
    if( p[6] < 1 || p[6] > A5K_NONE )
      continue;
    A5KeepSpan *s = f->job_span + f->job_spans++;
    s->first = asp_ld32( p );
    s->n = (uint32_t)( p[4] | p[5] << 8 );
    s->level = p[6];
    }
  f->busy = 1;
  f->say_done = f->out_n = 0;
  pthread_cond_broadcast( &f->wake );
  }

// missing sound, or missing bits
static void on_sound( A5Fill *f, const unsigned char *b, size_t n, int64_t now )
  {
  int32_t pcm[A5K_MOST * A5K_BLOCK * A5K_CH];
  uint32_t crc[A5K_MOST];
  int level = b[1], k = b[2];
  size_t head = A5F_HEAD + 8 + ( b[0] == LOW ? 4 * (size_t)k : 0 );
  if( n <= head || k < 1 || k > A5K_MOST )
    return;
  pthread_mutex_lock( &f->m );
  A5KeepRun *r = NULL;
  for( int i = 0; i < f->theirs && f->who_known; i++ )
    if( ! memcmp( f->their[i].run, b + A5F_HEAD, 8 ) && ! memcmp( f->their[i].who, f->who, 16 ) )
      r = f->their[i].r;
  f->heard_at = now;
  pthread_mutex_unlock( &f->m );
  if( ! r )
    return;

  if( b[0] == FILL )
    {
    if( ! a5pack_sound_open( b + head, n - head, k, pcm ) )
      a5keep_put( r, asp_ld32( b + 4 ), k, 0, pcm );
    return;
    }
  for( int i = 0; i < k; i++ )
    crc[i] = asp_ld32( b + A5F_HEAD + 8 + 4 * i );
  if( ! a5pack_low_open( b + head, n - head, k, level, 0, pcm ) )
    a5keep_low( r, asp_ld32( b + 4 ), k, level, 0, pcm, crc );
  }

// a body from the other side
void a5fill_take( A5Fill *f, const unsigned char *b, size_t n, int64_t now )
  {
  if( n && ( b[0] == FILL || b[0] == LOW ) )
    {
    on_sound( f, b, n, now );
    return;
    }
  pthread_mutex_lock( &f->m );
  if( n && b[0] == RUNS )
    on_runs( f, b, n );
  else if( n && b[0] == WANT )
    on_want( f, b, n );
  else if( n >= 6 && b[0] == DONE && n >= 6 + (size_t)b[5] * 6 && n <= A5F_BODY && f->asking && ! f->done &&
           asp_ld32( b + 1 ) == f->batch )
    {
    memcpy( f->done_body.b, b, n );
    f->done_body.n = n;
    f->done = 1;
    f->done_at = now;
    }
  pthread_mutex_unlock( &f->m );
  }

// which runs we have. m is held
static size_t tell_runs( A5Fill *f, unsigned char *b )
  {
  b[0] = RUNS;
  memcpy( b + 1, f->me, 16 );
  b[17] = (unsigned char)( ( f->ended ? 1 : 0 ) | ( f->full && f->other_flags & 1 ? 2 : 0 ) | ( f->older ? 4 : 0 ) );
  asp_st32( b + 18, f->blocks );
  b[22] = (unsigned char)f->olds;
  b[23] = (unsigned char)( f->olds >> 8 );
  int n = f->olds < RUNS_TOLD ? f->olds : RUNS_TOLD;
  b[24] = (unsigned char)n;
  for( int i = 0; i < n; i++ )
    {
    f->told = ( f->told + 1 ) % f->olds;
    memcpy( b + 25 + 12 * i, f->old[f->told].run, 8 );
    asp_st32( b + 33 + 12 * i, f->old_blocks[f->told] );
    }
  size_t len = 25 + 12 * (size_t)n;
  asp_st32( b + len, f->upto );
  return len + 4;
  }

// what there is to say now
size_t a5fill_speak( A5Fill *f, int64_t now, int rtt, unsigned char body[A5F_BODY] )
  {
  size_t n = 0;
  pthread_mutex_lock( &f->m );
  if( f->with && now - f->runs_at >= RUNS_EVERY )
    {
    n = tell_runs( f, body );
    f->runs_at = now;
    }
  else if( f->with && f->asking && ! f->done &&
           ( ! f->want_at || ( now - f->heard_at > 1000 + 2 * rtt && now - f->want_at > 1000 + 2 * rtt ) ) )
    {
    n = f->want.n;
    memcpy( body, f->want.b, n );
    f->want_at = now;
    }
  else if( f->with && f->say_done && ! f->out_n )
    {
    n = f->last_done.n;
    memcpy( body, f->last_done.b, n );
    f->say_done = 0;
    }
  pthread_mutex_unlock( &f->m );
  return n;
  }

// the next packet of filling in
size_t a5fill_next( A5Fill *f, unsigned char body[A5F_BODY] )
  {
  size_t n = 0;
  pthread_mutex_lock( &f->m );
  if( f->out_n )
    {
    Body *b = f->out + f->out_from;
    n = b->n;
    memcpy( body, b->b, n );
    f->out_from = ( f->out_from + 1 ) % OUT;
    f->out_n--;
    pthread_cond_signal( &f->wake );
    }
  pthread_mutex_unlock( &f->m );
  return n;
  }

// the other side's input has ended
int a5fill_other_ended( A5Fill *f, uint32_t *blocks )
  {
  pthread_mutex_lock( &f->m );
  int ended = f->who_known && f->other_flags & 1;
  Theirs *t = ended ? theirs( f, f->live ) : NULL;
  *blocks = t ? t->blocks : 0;
  pthread_mutex_unlock( &f->m );
  return t != NULL;
  }

// the other side has all of ours
int a5fill_other_full( A5Fill *f )
  {
  pthread_mutex_lock( &f->m );
  int full = f->ended && f->who_known && f->other_flags & 2;
  pthread_mutex_unlock( &f->m );
  return full;
  }

// what the other side has not said it holds
int64_t a5fill_unconfirmed( A5Fill *f )
  {
  int64_t left = -1;
  pthread_mutex_lock( &f->m );
  if( f->who_known && f->other_flags & 2 )
    left = 0;
  else if( f->other_said )
    left = f->blocks > f->other_upto ? f->blocks - f->other_upto : 0;
  pthread_mutex_unlock( &f->m );
  return left;
  }

// only what was there at the start is to be fetched
void a5fill_finishing( A5Fill *f )
  {
  pthread_mutex_lock( &f->m );
  f->finishing = 1;
  pthread_mutex_unlock( &f->m );
  }

// what is due and not here whole
void a5fill_due( A5Fill *f, int64_t *part, int64_t *none )
  {
  *part = *none = 0;
  pthread_mutex_lock( &f->m );
  for( int i = 0; i < f->theirs && f->who_known; i++ )
    {
    Theirs *t = f->their + i;
    if( ! t->r || memcmp( t->who, f->who, 16 ) )
      continue;

    // the same end as when asking
    uint32_t end = due_end( f, t ), at = 0;

    A5KeepSpan s[SPANS];
    int got;
    while( at < end && ( got = a5keep_lacks( t->r, at, end, s, SPANS ) ) )
      for( int k = 0; k < got; k++ )
        {
        *( s[k].level == A5K_NONE ? none : part ) += s[k].n;
        at = s[k].first + s[k].n;
        }
    }
  pthread_mutex_unlock( &f->m );
  }

// how it stands
A5FillCount a5fill_count( A5Fill *f )
  {
  A5FillCount c;
  memset( &c, 0, sizeof c );
  pthread_mutex_lock( &f->m );
  c.runs = f->who_known ? f->other_runs + 1 : 0;
  for( int i = 0; i < f->theirs && f->who_known; i++ )
    if( f->their[i].r && ! memcmp( f->their[i].who, f->who, 16 ) )
      {
      A5KeepCount k = a5keep_count( f->their[i].r );
      c.known++;
      c.blocks += k.blocks;
      c.whole += k.whole;
      c.part += k.part;
      c.none += k.none;
      }
  c.full = f->full;
  c.asked = f->asked;
  c.sent = f->sent;
  pthread_mutex_unlock( &f->m );
  c.fault = a5keep_fault( f->keep );
  return c;
  }
