/* the listener's buffer, see a5jit.h */
#include <stdlib.h>
#include <string.h>
#include "a5jit.h"

#define MOST_BUFFER 50 /* ticks: 10 s */
#define LATE_SPAN 32 /* ticks looked back on for lateness */
#define LATE_BAD 8 /* late ones among them that mean the buffer is too short */
#define GROW 2          /* ticks the buffer grows by */
#define GROW_REST 10    /* ticks between growing */
#define AHEAD_SPAN 50 /* ticks it must have been too far ahead */

typedef struct
  {
  int64_t tick; /* -1 empty */
  uint32_t crc;
  int len, pieces, got;
  int64_t seen, asked; /* ms: a piece was first found missing, and last asked for */
  unsigned char have[A5JIT_PIECES / 8];
  unsigned char data[A5JIT_PIECE * A5JIT_PIECES];
  } Slot;

struct A5Jit
  {
  Slot *slot;
  int on, buffer, hold, most;
  int64_t grown; /* when it last grew, in ticks gone out */
  int64_t next, newest, end; /* next to be heard, newest of which a piece came, and the length once known (or -1) */
  int newest_piece;
  int64_t was_late[LATE_SPAN],
      late_when[LATE_SPAN]; /* the last ticks that came late, and how many had gone out by then */
  int late_at, late_by;
  int64_t late_newest, heard; /* the newest that came late, and the last tick played */
  int ahead_least, ahead_n;
  A5JitCount c;
  };

// make one
A5Jit *a5jit_new( void )
  {
  A5Jit *j = calloc( 1, sizeof *j );
  if( ! j )
    return NULL;
  j->slot = calloc( A5JIT_RING, sizeof *j->slot );
  if( ! j->slot )
    {
    free( j );
    return NULL;
    }
  return j;
  }

// free it
void a5jit_free( A5Jit *j )
  {
  if( ! j )
    return;
  free( j->slot );
  free( j );
  }

// forget lateness: a change was just made
static void settle( A5Jit *j )
  {
  for( int i = 0; i < LATE_SPAN; i++ )
    j->was_late[i] = -1;
  j->late_at = j->late_by = 0;
  j->late_newest = -1;
  j->ahead_n = 0;
  }

// a new stream
void a5jit_start( A5Jit *j, uint32_t tick, int buffer )
  {
  for( int i = 0; i < A5JIT_RING; i++ )
    j->slot[i].tick = -1;
  j->on = 1;
  j->buffer = buffer < 1 ? 1 : buffer > MOST_BUFFER ? MOST_BUFFER : buffer;
  j->hold = j->buffer;
  j->next = tick;
  j->newest = (int64_t)tick - 1;
  j->newest_piece = 0;
  j->end = -1;
  j->heard = (int64_t)tick - 1;
  settle( j );
  }

// how far the buffer may grow
void a5jit_most( A5Jit *j, int most )
  {
  j->most = most > MOST_BUFFER ? MOST_BUFFER : most;
  }

// is a piece here
static int has( const Slot *s, int piece )
  {
  return s->have[piece / 8] >> ( piece % 8 ) & 1;
  }

// note a tick that came when its time had passed
static void late( A5Jit *j, int64_t tick )
  {
  for( int i = 0; i < LATE_SPAN; i++ )
    if( j->was_late[i] == tick )
      return;
  j->was_late[j->late_at] = tick;
  j->late_when[j->late_at] = j->c.out;
  j->late_at = ( j->late_at + 1 ) % LATE_SPAN;
  j->c.late++;
  if( tick > j->late_newest )
    j->late_newest = tick;
  if( j->next - tick > j->late_by )
    j->late_by = (int)( j->next - tick );
  }

// a piece
int a5jit_put( A5Jit *j, const A5JitHead *h, int piece, int again, const unsigned char *p, int n )
  {
  int64_t tick = h->tick;
  if( ! j->on || h->len < 1 || h->pieces < 1 || h->pieces > A5JIT_PIECES || piece < 0 || piece >= h->pieces ||
      h->pieces != ( h->len + A5JIT_PIECE - 1 ) / A5JIT_PIECE ||
      n != ( piece == h->pieces - 1 ? h->len - piece * A5JIT_PIECE : A5JIT_PIECE ) )
    return -1;

  if( tick < j->next )
    {
    if( ! again )
      late( j, tick );
    return 0;
    }
  if( tick >= j->next + A5JIT_RING )
    return 0;

  Slot *s = j->slot + tick % A5JIT_RING;
  if( s->tick != tick || ! s->pieces )
    {
    s->tick = tick;
    s->crc = h->crc;
    s->len = h->len;
    s->pieces = h->pieces;
    s->got = 0;
    s->seen = s->asked = 0;
    memset( s->have, 0, sizeof s->have );
    }
  if( s->len != h->len || s->crc != h->crc )
    return -1;

  if( tick > j->newest )
    {
    j->newest = tick;
    j->newest_piece = piece;
    }
  else if( tick == j->newest && piece > j->newest_piece )
    j->newest_piece = piece;

  if( has( s, piece ) )
    return 0;
  memcpy( s->data + piece * A5JIT_PIECE, p, (size_t)n );
  s->have[piece / 8] |= (unsigned char)( 1 << piece % 8 );
  s->got++;
  return 1;
  }

// the length is known
void a5jit_end( A5Jit *j, uint32_t ticks )
  {
  if( j->on )
    j->end = ticks;
  }

// ticks held ahead of the one to be heard next
int a5jit_ahead( const A5Jit *j )
  {
  return j->on ? (int)( j->newest - j->next + 1 ) : 0;
  }

// too late, or too far ahead, for long enough to be no accident: move the stream by whole ticks
static void correct( A5Jit *j )
  {
  int n = 0;
  for( int i = 0; i < LATE_SPAN; i++ )
    n += j->was_late[i] >= 0 && j->late_when[i] >= j->c.out - LATE_SPAN;

  // nothing after the newest late one was heard: go on from there, with a full buffer, as at the start
  if( n >= LATE_BAD && j->heard <= j->late_newest )
    {
    j->next = j->late_newest + 1;
    j->hold = j->buffer;
    j->c.shifts++;
    settle( j );
    return;
    }

  // some come in time and some do not: a longer buffer
  if( n >= LATE_BAD )
    {
    j->hold = j->late_by + 1;
    if( j->hold > MOST_BUFFER )
      j->hold = MOST_BUFFER;
    j->buffer += j->hold;
    if( j->buffer > MOST_BUFFER )
      j->buffer = MOST_BUFFER;
    j->c.shifts++;
    settle( j );
    return;
    }

  int ahead = a5jit_ahead( j );
  if( ! j->ahead_n || ahead < j->ahead_least )
    j->ahead_least = ahead;
  if( ++j->ahead_n < AHEAD_SPAN )
    return;

  int over = j->ahead_least - j->buffer;
  if( over > 2 )
    {
    j->next += over;
    j->c.skips += over;
    j->c.shifts++;
    settle( j );
    }
  j->ahead_n = 0;
  }

// one tick goes out
A5JitWhat a5jit_due( A5Jit *j, A5JitHead *h, unsigned char *out )
  {
  j->c.out++;
  if( ! j->on )
    {
    j->c.waits++;
    return A5J_WAIT;
    }

  if( ! j->hold )
    correct( j );
  if( j->hold )
    {
    j->hold--;
    j->c.holds++;
    return A5J_HOLD;
    }

  if( j->end >= 0 && j->next >= j->end )
    {
    j->on = 0;
    j->c.waits++;
    return A5J_WAIT;
    }

  Slot *s = j->slot + j->next % A5JIT_RING;
  h->tick = (uint32_t)j->next;

  // not there. silence is needed now in any case, so let it wait, and those behind it too
  int whole = s->tick == j->next && s->pieces && s->got == s->pieces;
  if( ! whole && j->buffer < j->most && ( ! j->grown || j->c.out - j->grown > GROW_REST ) )
    {
    int by = j->most - j->buffer < GROW ? j->most - j->buffer : GROW;
    j->buffer += by;
    j->hold = by - 1;
    j->grown = j->c.out;
    j->c.shifts++;
    j->c.holds++;
    settle( j );
    return A5J_HOLD;
    }
  j->next++;
  if( whole )
    j->heard = j->next - 1;
  if( ! whole )
    {
    j->c.gaps++;
    return A5J_GAP;
    }

  h->crc = s->crc;
  h->len = s->len;
  h->pieces = s->pieces;
  memcpy( out, s->data, (size_t)s->len );
  j->c.played++;
  return A5J_PLAY;
  }

// what to ask for. pieces go out in order, so one is missing when a later one has come
int a5jit_wants( A5Jit *j, int64_t now, int settle_ms, int again, A5JitWant *w, int most )
  {
  int n = 0;
  if( ! j->on )
    return 0;

  for( int64_t t = j->next; t <= j->newest && n < most; t++ )
    {
    Slot *s = j->slot + t % A5JIT_RING;
    if( s->tick != t )
      {
      s->tick = t;
      s->len = s->pieces = s->got = 0;
      s->crc = 0;
      s->seen = s->asked = 0;
      memset( s->have, 0, sizeof s->have );
      }

    int upto = t == j->newest ? j->newest_piece : s->pieces ? s->pieces : A5JIT_PIECES, missing = 0;
    A5JitWant ask;
    memset( &ask, 0, sizeof ask );
    ask.tick = (uint32_t)t;
    for( int i = 0; i < upto; i++ )
      if( ! has( s, i ) )
        {
        ask.bits[i / 8] |= (unsigned char)( 1 << i % 8 );
        missing = 1;
        }
    if( ! missing )
      continue;

    if( ! s->seen )
      s->seen = now;
    if( now - s->seen < settle_ms || ( s->asked && now - s->asked < again ) )
      continue;
    s->asked = now;
    w[n++] = ask;
    }
  return n;
  }

// the next tick to be heard
int32_t a5jit_next( const A5Jit *j )
  {
  return (int32_t)( j->next - j->hold );
  }

// the buffer asked for, and what was added since
int a5jit_buffer( const A5Jit *j )
  {
  return j->buffer;
  }

// what has gone out
A5JitCount a5jit_count( const A5Jit *j )
  {
  return j->c;
  }
