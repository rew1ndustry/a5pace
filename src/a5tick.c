#include <string.h>
#include "a5tick.h"

/* --- the arithmetic --- */

// a sample at a level: a shift, right is quieter, left is louder; off gives 0
int64_t asp_level( int64_t x, int lev )
  {
  if( lev == ASP_LEV_OFF )
    return 0;
  if( lev >= 0 )
    return x >> lev; /* arithmetic shift, as on every target we build for */
  return (int64_t)( (uint64_t)x << -lev );
  }

// put frames of an add into a mix: away as they were heard, in as they are to be heard
void asp_mix_add( const A5Add *d, int64_t skip, int64_t n, int64_t *mix )
  {
  const A5View f = d->from, t = d->to;
  const int32_t *p = d->pcm + skip * d->ch;

  for( int64_t i = 0; i < n; i++ )
    {
    mix[0] += asp_level( p[t.src[0]], t.lev[0] ) - asp_level( p[f.src[0]], f.lev[0] );
    mix[1] += asp_level( p[t.src[1]], t.lev[1] ) - asp_level( p[f.src[1]], f.lev[1] );
    mix += 2;
    p += d->ch;
    }
  }

/* the shift that brings a loop of this peak (peak to peak) down to fit 32 bits */
static int fit_shift( uint64_t peak )
  {
  int msb = 0;

  for( uint64_t p = peak | 1; p; p >>= 1 )
    msb++; /* 64 - clz( peak | 1 ) */
  return msb > 30 ? msb - 30 : 0;
  }

/* v held between -top - 1 and top */
static int64_t hold( int64_t v, int64_t top )
  {
  return v > top ? top : v < -top - 1 ? -top - 1 : v;
  }

/* far above any output sample, even after a fade's smallest share of it (1 / ASP_TICK), yet small enough that
   the difference of two of these times ASP_TICK fits 64 bits */
#define FADE_TOP ( ( (int64_t)1 << 48 ) - 1 )

/* one sample on its way from the old shift to the new: frame i (from 1) of n. a straight line between the sample at the
   one shift and at the other, in whole numbers; at i = n it is exactly the sample at the new shift */
static int64_t fade( int64_t sam, int old, int sh, int64_t i, int64_t n )
  {
  int64_t a = hold( sam >> old, FADE_TOP ), b = hold( sam >> sh, FADE_TOP );

  return a + ( b - a ) * i / n;
  }

// make output samples from mix, shifted down by as much as the peak needs; returns the new peak
uint64_t asp_mix_out( uint64_t peak, int32_t *pcm, int64_t n, const int64_t *mix, int *shift )
  {
  int sh = fit_shift( peak ), old = shift ? *shift : sh;
  int64_t min = 0, max = 0;

  for( int64_t i = 0; i < 2 * n; i++ )
    {
    /* steady: exact, as asp4. if the shift has changed, a step of 6 dB or more: fade across this tick */
    int64_t v = old == sh ? mix[i] >> sh : fade( mix[i], old, sh, i / 2 + 1, n );
    v = hold( v, INT32_MAX );
    pcm[i] = (int32_t)v;

    if( i == 0 )
      min = max = v;
    if( v < min )
      min = v;
    else if( v > max )
      max = v;
    }

  if( shift )
    *shift = sh;
  return (uint64_t)( max - min ) > peak ? (uint64_t)( max - min ) : peak;
  }

/* --- frames and chips --- */

// a / b rounded down, also below zero
static int64_t fdiv_( int64_t a, int64_t b )
  {
  int64_t q = a / b;
  return a % b < 0 ? q - 1 : q;
  }

// the remainder that goes with fdiv_: never negative
static int64_t fmod_( int64_t a, int64_t b )
  {
  int64_t r = a % b;
  return r < 0 ? r + b : r;
  }

// the lap chip a is in
int64_t a5tick_lap( const A5Tick *t, int64_t a )
  {
  return fdiv_( a, t->chips );
  }

// the number of chip a in the loop file
int64_t a5tick_number( const A5Tick *t, int64_t a )
  {
  return fmod_( a, t->chips );
  }

// the frames in chip a (the last one of the loop may be short)
static int64_t chip_frames( const A5Tick *t, int64_t a )
  {
  int64_t k = a5tick_number( t, a );
  return k == t->chips - 1 ? t->size - k * ASP_TICK : ASP_TICK;
  }

// the chip that holds frame F
static int64_t chip_of( const A5Tick *t, int64_t F )
  {
  int64_t lap = fdiv_( F, t->size );
  return lap * t->chips + ( F - lap * t->size ) / ASP_TICK;
  }

// the first frame of chip a
int64_t a5tick_start( const A5Tick *t, int64_t a )
  {
  return a5tick_lap( t, a ) * t->size + a5tick_number( t, a ) * ASP_TICK;
  }

// the first chip the output of this tick touches
int64_t a5tick_playing( const A5Tick *t )
  {
  return chip_of( t, t->P + t->latency );
  }

// the last chip the output of this tick touches: the front of the window
int64_t a5tick_front( const A5Tick *t )
  {
  return chip_of( t, t->P + t->latency + ASP_TICK - 1 );
  }

// loop position p as a frame near the record head
int64_t a5tick_near( const A5Tick *t, int64_t p )
  {
  int64_t d = fmod_( p - t->P, t->size );

  if( d >= t->size - ASP_TICK )
    d -= t->size; /* at most a tick behind the record head (a pre-roll), or ahead */
  return t->P + d;
  }

/* --- the window --- */

// a loop of size frames; nothing is held yet
void a5tick_init( A5Tick *t, int64_t size, uint64_t peak )
  {
  memset( t, 0, sizeof *t );
  t->size = size;
  t->chips = ( size + ASP_TICK - 1 ) / ASP_TICK;
  t->peak = peak;
  }

// the loop must be longer than the window, or a chip would be held twice
int a5tick_fits( int64_t size, int64_t latency )
  {
  return size >= latency + 4 * ASP_TICK;
  }

// the chips of the round trip, and some for the ends
int a5tick_room( int64_t latency )
  {
  return (int)( latency / ASP_TICK ) + 8;
  }

// start the window, empty, at the chip just behind the record head
void a5tick_open( A5Tick *t, A5Chip *win, int cap, int64_t latency, int64_t P )
  {
  t->win = win;
  t->cap = cap;
  t->latency = latency;
  t->P = P;
  for( int i = 0; i < cap; i++ )
    win[i].a = INT64_MIN;

  t->first = t->end = chip_of( t, P - ASP_TICK );
  t->enter = chip_of( t, P );
  t->on = 1;
  }

// the record head is at frame P now
void a5tick_begin( A5Tick *t, int64_t P )
  {
  t->P = P;
  }

// where chip a is kept in the window
static A5Chip *slot( A5Tick *t, int64_t a )
  {
  return t->win + fmod_( a, t->cap );
  }

// chip a, if the window holds it, else NULL
A5Chip *a5tick_chip( A5Tick *t, int64_t a )
  {
  if( ! t->on || a < t->first || a >= t->end )
    return NULL;
  A5Chip *w = slot( t, a );
  return w->a == a ? w : NULL;
  }

/* the back of the window, once the record head is a tick past its end (a pre-roll can still reach back into it): it
   leaves the window */
A5Chip *a5tick_out( A5Tick *t )
  {
  if( t->first >= t->end || a5tick_start( t, t->first ) + chip_frames( t, t->first ) > t->P - ASP_TICK )
    return NULL;
  return slot( t, t->first++ );
  }

// the next chip in front, up to the last the coming output touches: it is in the window from now on
A5Chip *a5tick_in( A5Tick *t )
  {
  if( t->end > a5tick_front( t ) )
    return NULL;
  A5Chip *w = slot( t, t->end );
  w->a = t->end++;
  return w;
  }

// every chip leaves, the back first, and then the window is closed
A5Chip *a5tick_flush( A5Tick *t )
  {
  if( t->on && t->first < t->end )
    return slot( t, t->first++ );
  t->on = 0;
  return NULL;
  }

// the chips the record head enters in this tick take the iteration
void a5tick_enter( A5Tick *t, uint64_t iter )
  {
  for( int64_t last = chip_of( t, t->P + ASP_TICK - 1 ); t->enter <= last; t->enter++ )
    {
    A5Chip *w = a5tick_chip( t, t->enter );
    if( w )
      w->iter = iter;
    }
  }

/* the frames at F in the window: the mix there and how many frames of that chip are left, or NULL */
static int64_t *at( A5Tick *t, int64_t F, int64_t *room, A5Chip **chip )
  {
  int64_t a = chip_of( t, F ), off = F - a5tick_start( t, a );
  A5Chip *w = a5tick_chip( t, a );

  if( ! w )
    return NULL;
  *room = chip_frames( t, a ) - off;
  if( chip )
    *chip = w;
  return w->mix + 2 * off;
  }

// do a list of adds, each split where it passes from chip to chip
int a5tick_add( A5Tick *t, const A5Add *list, int n )
  {
  int rc = 0;

  for( int i = 0; i < n; i++ )
    for( int64_t done = 0; done < list[i].n; )
      {
      int64_t room, left = list[i].n - done, *m = at( t, list[i].at + done, &room, NULL );
      if( ! m )
        {
        rc = -1;
        break;
        }
      int64_t k = left < room ? left : room;
      asp_mix_add( list + i, done, k, m );
      done += k;
      }
  return rc;
  }

/* --- the output --- */

/* the loop's range (max - min over both channels) on every chip the output of this tick touches: the gain lookahead. a
   chip is looked at whole, so the fade may start up to one chip early (safe), and a clip never reaches the output
   unannounced */
static uint64_t look( A5Tick *t )
  {
  int64_t lo = 0, hi = 0;

  for( int64_t a = a5tick_playing( t ), last = a5tick_front( t ); a <= last; a++ )
    {
    const A5Chip *w = a5tick_chip( t, a );
    int64_t n = w ? 2 * chip_frames( t, a ) : 0;
    for( int64_t i = 0; i < n; i++ )
      {
      int64_t v = w->mix[i];
      if( v < lo )
        lo = v;
      else if( v > hi )
        hi = v;
      }
    }
  return (uint64_t)( hi - lo );
  }

/* one tick of output from the window, silence where it is not held. if the loop has become too loud the shift changes
   and the fade is over this tick, before the loud chip is played. the shift goes on the chips it was played from */
void a5tick_play( A5Tick *t, int32_t *out )
  {
  int64_t F = t->P + t->latency, room, *m;
  A5Chip *w;
  uint64_t range = look( t );

  if( range > t->peak )
    t->peak = range;

  memset( t->mix, 0, sizeof t->mix );
  for( int64_t i = 0; i < ASP_TICK && ( m = at( t, F + i, &room, NULL ) ); i += room )
    memcpy( t->mix + 2 * i, m, sizeof *m * 2 * (size_t)( ASP_TICK - i < room ? ASP_TICK - i : room ) );

  t->peak = asp_mix_out( t->peak, out, ASP_TICK, t->mix, &t->out_shift );

  for( int64_t i = 0; i < ASP_TICK && at( t, F + i, &room, &w ); i += room )
    w->out_shift = t->out_shift;
  }
