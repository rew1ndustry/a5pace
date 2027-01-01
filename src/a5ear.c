/* the listener's buffer for sound in blocks, see a5ear.h. how the stream is moved is as in a5jit.c */
#include <stdlib.h>
#include <string.h>
#include "a5ear.h"

#define RING 128 /* ticks held */
#define SAMPLES ( A5K_BLOCK * A5K_CH )
#define MOST_BUFFER 50 /* ticks: 10 s */
#define LATE_SPAN 32 /* ticks looked back on for lateness */
#define LATE_BAD 8 /* late ones among them that mean the buffer is too short */
#define GROW 2 /* ticks the buffer grows by */
#define GROW_REST 10 /* ticks between growing */
#define AHEAD_SPAN 50 /* ticks it must have been too far ahead */

typedef struct
  {
  int64_t tick; /* -1 empty */
  int got;
  unsigned char level[A5EAR_TICK]; /* A5K_NONE: not here */
  int64_t seen[A5EAR_TICK], asked[A5EAR_TICK]; /* ms: first found missing, and last asked for */
  int32_t pcm[A5EAR_TICK * SAMPLES];
  } Slot;

struct A5Ear
  {
  Slot *slot;
  int on, buffer, hold, most;
  int64_t grown; /* when it last grew, in ticks gone out */
  int64_t next, newest, end; /* next tick to be heard, newest block here, and the length in blocks (or -1) */
  int64_t was_late[LATE_SPAN], late_when[LATE_SPAN]; /* the last late ticks, and how many had gone out by then */
  int late_at, late_by;
  int64_t late_newest, heard; /* the newest that came late, and the last tick played */
  int ahead_least, ahead_n;
  A5EarCount c;
  };

// make one
A5Ear *a5ear_new( void )
  {
  A5Ear *e = calloc( 1, sizeof *e );
  if( ! e )
    return NULL;
  e->slot = calloc( RING, sizeof *e->slot );
  if( ! e->slot )
    {
    free( e );
    return NULL;
    }
  return e;
  }

// free it
void a5ear_free( A5Ear *e )
  {
  if( ! e )
    return;
  free( e->slot );
  free( e );
  }

// forget lateness: a change was just made
static void settle_down( A5Ear *e )
  {
  for( int i = 0; i < LATE_SPAN; i++ )
    e->was_late[i] = -1;
  e->late_at = e->late_by = 0;
  e->late_newest = -1;
  e->ahead_n = 0;
  }

// keep a number of ticks within what the ring can hold
static int within( int n )
  {
  return n < 1 ? 1 : n > MOST_BUFFER ? MOST_BUFFER : n;
  }

// a new stream
void a5ear_start( A5Ear *e, uint32_t block, int buffer, int most )
  {
  for( int i = 0; i < RING; i++ )
    e->slot[i].tick = -1;
  e->on = 1;
  e->hold = e->buffer = within( buffer );
  e->most = within( most );
  e->next = ( (int64_t)block + A5EAR_TICK - 1 ) / A5EAR_TICK;
  e->newest = (int64_t)block - 1;
  e->end = -1;
  e->heard = e->next - 1;
  settle_down( e );
  }

// the place for a tick, empty if it was another's
static Slot *slot( A5Ear *e, int64_t tick )
  {
  Slot *s = e->slot + tick % RING;
  if( s->tick != tick )
    {
    s->tick = tick;
    s->got = 0;
    memset( s->level, A5K_NONE, sizeof s->level );
    memset( s->seen, 0, sizeof s->seen );
    memset( s->asked, 0, sizeof s->asked );
    }
  return s;
  }

// note a tick of which something came when its time had passed
static void late( A5Ear *e, int64_t tick )
  {
  for( int i = 0; i < LATE_SPAN; i++ )
    if( e->was_late[i] == tick )
      return;
  e->was_late[e->late_at] = tick;
  e->late_when[e->late_at] = e->c.out;
  e->late_at = ( e->late_at + 1 ) % LATE_SPAN;
  e->c.late++;
  if( tick > e->late_newest )
    e->late_newest = tick;
  if( e->next - tick > e->late_by )
    e->late_by = (int)( e->next - tick );
  }

// blocks
void a5ear_put( A5Ear *e, uint32_t first, int n, int level, int again, const int32_t *pcm )
  {
  if( ! e->on )
    return;

  for( int i = 0; i < n; i++ )
    {
    int64_t block = (int64_t)first + i, tick = block / A5EAR_TICK;
    if( tick < e->next )
      {
      if( ! again )
        late( e, tick );
      continue;
      }
    if( tick >= e->next + RING )
      return;

    if( block > e->newest )
      e->newest = block;
    Slot *s = slot( e, tick );
    int b = (int)( block % A5EAR_TICK );
    if( level >= s->level[b] )
      continue;
    s->got += s->level[b] == A5K_NONE;
    s->level[b] = (unsigned char)level;
    memcpy( s->pcm + b * SAMPLES, pcm + i * SAMPLES, A5K_BYTES );
    }
  }

// the length is known
void a5ear_end( A5Ear *e, uint32_t blocks )
  {
  if( e->on )
    e->end = blocks;
  }

// ticks held ahead of the one to be heard next
int a5ear_ahead( const A5Ear *e )
  {
  return e->on && e->newest >= 0 ? (int)( e->newest / A5EAR_TICK - e->next + 1 ) : 0;
  }

// too late, or too far ahead, for long enough to be no accident: move the stream by whole ticks
static void correct( A5Ear *e )
  {
  int n = 0;
  for( int i = 0; i < LATE_SPAN; i++ )
    n += e->was_late[i] >= 0 && e->late_when[i] >= e->c.out - LATE_SPAN;

  // nothing after the newest late one was heard: go on from there, with a full buffer, as at the start
  if( n >= LATE_BAD && e->heard <= e->late_newest )
    {
    e->next = e->late_newest + 1;
    e->hold = e->buffer;
    e->c.shifts++;
    settle_down( e );
    return;
    }

  // some come in time and some do not: a longer buffer, as far as it may grow
  if( n >= LATE_BAD )
    {
    int by = e->late_by + 1;
    if( by > e->most - e->buffer )
      by = e->most - e->buffer;
    if( by > 0 )
      {
      e->hold = by;
      e->buffer += by;
      e->c.shifts++;
      }
    settle_down( e );
    return;
    }

  int ahead = a5ear_ahead( e );
  if( ! e->ahead_n || ahead < e->ahead_least )
    e->ahead_least = ahead;
  if( ++e->ahead_n < AHEAD_SPAN )
    return;

  int over = e->ahead_least - e->buffer;
  if( over > 2 )
    {
    e->next += over;
    e->c.skips += over;
    e->c.shifts++;
    settle_down( e );
    }
  e->ahead_n = 0;
  }

// one tick goes out
A5EarWhat a5ear_due( A5Ear *e, int32_t *pcm, uint32_t *tick, int *missing )
  {
  memset( pcm, 0, A5EAR_TICK * A5K_BYTES );
  *missing = A5EAR_TICK;
  e->c.out++;
  if( ! e->on )
    {
    e->c.waits++;
    return A5E_WAIT;
    }

  if( ! e->hold )
    correct( e );
  if( e->hold )
    {
    e->hold--;
    e->c.holds++;
    return A5E_HOLD;
    }

  if( e->end >= 0 && e->next * A5EAR_TICK >= e->end )
    {
    e->on = 0;
    e->c.waits++;
    return A5E_WAIT;
    }

  // nothing of it is there. silence is needed now in any case, so let it wait, and those behind it too
  Slot *s = slot( e, e->next );
  if( ! s->got && e->buffer < e->most && ( ! e->grown || e->c.out - e->grown > GROW_REST ) )
    {
    int by = e->most - e->buffer < GROW ? e->most - e->buffer : GROW;
    e->buffer += by;
    e->hold = by - 1;
    e->grown = e->c.out;
    e->c.shifts++;
    e->c.holds++;
    settle_down( e );
    return A5E_HOLD;
    }

  *tick = (uint32_t)e->next++;
  *missing = A5EAR_TICK - s->got;
  if( ! s->got )
    {
    e->c.gaps++;
    return A5E_GAP;
    }

  for( int b = 0; b < A5EAR_TICK; b++ )
    if( s->level[b] != A5K_NONE )
      memcpy( pcm + b * SAMPLES, s->pcm + b * SAMPLES, A5K_BYTES );
  e->heard = e->next - 1;
  e->c.played++;
  e->c.missing += *missing;
  return A5E_PLAY;
  }

// what to ask for. blocks go out in order, so one is missing when a later one has come
int a5ear_wants( A5Ear *e, int64_t now, int settle, int again, A5EarSpan *w, int most )
  {
  int n = 0;
  if( ! e->on )
    return 0;

  for( int64_t block = e->next * A5EAR_TICK; block < e->newest; block++ )
    {
    Slot *s = slot( e, block / A5EAR_TICK );
    int b = (int)( block % A5EAR_TICK );
    if( s->level[b] != A5K_NONE )
      continue;
    if( ! s->seen[b] )
      s->seen[b] = now;
    if( now - s->seen[b] < settle || ( s->asked[b] && now - s->asked[b] < again ) )
      continue;

    if( n && w[n - 1].first + (uint32_t)w[n - 1].n == block && w[n - 1].n < A5K_MOST )
      w[n - 1].n++;
    else if( n == most )
      break;
    else
      {
      w[n].first = (uint32_t)block;
      w[n++].n = 1;
      }
    s->asked[b] = now;
    }
  return n;
  }

// the next tick to be heard
int32_t a5ear_next( const A5Ear *e )
  {
  return (int32_t)( e->next - e->hold );
  }

// the buffer asked for, and what was added since
int a5ear_buffer( const A5Ear *e )
  {
  return e->buffer;
  }

// what has gone out
A5EarCount a5ear_count( const A5Ear *e )
  {
  return e->c;
  }
