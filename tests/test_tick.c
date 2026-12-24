/* a5tick on its own: the output fade against the floating point one it replaced, and the window against a loop kept the
   plain way */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5tick.h"

static int fails;
#define CHECK( x )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( x ) )                                                                                                      \
      {                                                                                                                \
      fprintf( stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x );                                                    \
      fails++;                                                                                                         \
      }                                                                                                                \
    } while( 0 )

static int64_t mix[2 * ASP_TICK];
static int32_t out[2 * ASP_TICK];
static uint64_t rnd = 88172645463325252ULL;

/* repeatable noise of so many bits, either sign */
static int64_t noise( int bits )
  {
  rnd ^= rnd << 13;
  rnd ^= rnd >> 7;
  rnd ^= rnd << 17;
  return (int64_t)rnd >> ( 63 - bits );
  }

/* the fade as it was until December 2026, in floating point */
static int64_t old_fade( int64_t sam, int old, int sh, int64_t i, int64_t n )
  {
  double s0 = ldexp( 1.0, -old ), s1 = ldexp( 1.0, -sh );
  double d = (double)sam * ( s0 + ( s1 - s0 ) * ( (double)i / (double)n ) );

  d = d < 0 ? d - 0.5 : d + 0.5;
  return d > 2147483647.0 ? 2147483647 : d < -2147483648.0 ? -2147483647 - 1 : (int64_t)d;
  }

/* a peak that asks for this shift */
static uint64_t peak_for( int sh )
  {
  return sh ? (uint64_t)1 << ( 29 + sh ) : 1;
  }

/* every change of shift, up and down, on noise that fills the loop and on a steady level */
static void fades( void )
  {
  int64_t worst = 0;

  for( int old = 0; old <= 12; old++ )
    for( int sh = 0; sh <= 12; sh++ )
      {
      int s = old, bits = 29 + ( old > sh ? old : sh );
      for( int i = 0; i < 2 * ASP_TICK; i++ )
        mix[i] = noise( bits );
      asp_mix_out( peak_for( sh ), out, ASP_TICK, mix, &s );
      CHECK( s == sh );
      for( int i = 0; i < 2 * ASP_TICK && old != sh; i++ )
        {
        int64_t d = llabs( out[i] - old_fade( mix[i], old, sh, i / 2 + 1, ASP_TICK ) );
        worst = d > worst ? d : worst;
        }

      /* the last frame is what the next tick goes on with */
      CHECK( old > sh || out[2 * ASP_TICK - 1] == mix[2 * ASP_TICK - 1] >> sh );

      /* a steady level moves in even steps, one way only: no click */
      int64_t lev = ( (int64_t)1 << ( 30 + ( old < sh ? old : sh ) ) ) - 1, a = lev >> old, b = lev >> sh;
      for( int i = 0; i < 2 * ASP_TICK; i++ )
        mix[i] = i & 1 ? -lev : lev;
      s = old;
      asp_mix_out( peak_for( sh ), out, ASP_TICK, mix, &s );
      int64_t was = a, most = llabs( b - a ) / ASP_TICK + 1;
      for( int i = 0; i < ASP_TICK; i++ )
        {
        int64_t step = out[2 * i] - was;
        CHECK( llabs( step ) <= most && ( a < b ? step >= 0 : step <= 0 ) );
        was = out[2 * i];
        }
      CHECK( was == b );
      }

  printf( "the fade is within %lld of the floating point one, in 2147483648\n", (long long)worst );
  CHECK( worst <= 2 );
  }

/* sums far too big for the output are held at full scale, never wrapped round */
static void extremes( void )
  {
  for( int i = 0; i < 2 * ASP_TICK; i++ )
    mix[i] = i & 1 ? INT64_MIN : INT64_MAX;
  int s = 0;
  asp_mix_out( peak_for( 3 ), out, ASP_TICK, mix, &s );
  int ok = 1;
  for( int i = 0; i < 2 * ASP_TICK; i++ )
    ok &= out[i] == ( i & 1 ? INT32_MIN : INT32_MAX );
  CHECK( ok );
  }

/* --- the window, against a loop kept the plain way --- */

#define LOOP ( 9 * ASP_TICK + 1234 ) /* the last chip is short */
#define LAT 23456
#define TICKS 300

static int64_t disk[2 * LOOP], model[2 * LOOP]; /* the loop file, and what the loop should be */
static uint64_t disk_iter[LOOP / ASP_TICK + 1];
static A5Tick tk;

/* the frames in chip k of the loop */
static int64_t frames_in( int64_t k )
  {
  return k == LOOP / ASP_TICK ? LOOP % ASP_TICK : ASP_TICK;
  }

/* the host's side: a chip goes to the file */
static void to_disk( const A5Chip *w )
  {
  int64_t k = a5tick_number( &tk, w->a );

  memcpy( disk + 2 * k * ASP_TICK, w->mix, 16 * (size_t)frames_in( k ) );
  disk_iter[k] = w->iter;
  }

/* a chip comes from the file */
static void from_disk( A5Chip *w )
  {
  int64_t k = a5tick_number( &tk, w->a );

  memcpy( w->mix, disk + 2 * k * ASP_TICK, 16 * (size_t)frames_in( k ) );
  w->iter = disk_iter[k];
  w->out_shift = 0;
  w->flags = 0;
  }

/* an add done the plain way, a frame at a time */
static void plain( const A5Add *d )
  {
  for( int64_t i = 0; i < d->n; i++ )
    for( int side = 0; side < 2; side++ )
      {
      const int32_t *p = d->pcm + i * d->ch;
      int64_t *m = model + 2 * ( ( d->at + i ) % LOOP ) + side;
      *m += asp_level( p[d->to.src[side]], d->to.lev[side] ) - asp_level( p[d->from.src[side]], d->from.lev[side] );
      }
  }

/* a level: off, or -2 to 5 */
static int some_level( void )
  {
  int64_t v = llabs( noise( 8 ) ) % 9;
  return v == 8 ? ASP_LEV_OFF : (int)v - 2;
  }

/* a list of adds of every shape, near the record head or on the chips being played, some across two or three chips */
static int make_adds( A5Add *list, int64_t P )
  {
  static int32_t pcm[2 * ASP_TICK];
  int n = (int)( llabs( noise( 10 ) ) % ( A5T_ADDS + 1 ) );

  for( int i = 0; i < 2 * ASP_TICK; i++ )
    pcm[i] = (int32_t)noise( 28 );
  for( int i = 0; i < n; i++ )
    {
    int64_t skip = llabs( noise( 13 ) );
    int ch = 1 + ( i & 1 );
    list[i] = ( A5Add ){ .at = P + skip, .n = ASP_TICK - skip, .pcm = pcm, .ch = ch };
    if( i % 3 == 0 )
      list[i].at = P + LAT + ASP_TICK - list[i].n; /* where the output is */
    if( i % 3 == 1 && P >= ASP_TICK )
      list[i].at = P - skip; /* a pre-roll */
    for( int side = 0; side < 2; side++ )
      {
      list[i].from.src[side] = ch == 2 ? side : 0;
      list[i].to.src[side] = ch == 2 ? ! side : 0;
      list[i].from.lev[side] = some_level();
      list[i].to.lev[side] = some_level();
      }
    }
  return n;
  }

/* a few laps with adds in every tick: what is heard and what is written are what the plain loop says */
static void window( void )
  {
  static A5Chip win[16];
  int room = a5tick_room( LAT ), heard = 1, k = 0;
  A5Add list[A5T_ADDS];
  A5Chip *w;

  CHECK( room <= 16 && a5tick_fits( LOOP, LAT ) && ! a5tick_fits( LAT + 4 * ASP_TICK - 1, LAT ) );
  a5tick_init( &tk, LOOP, 0 );
  CHECK( tk.chips == LOOP / ASP_TICK + 1 );
  a5tick_open( &tk, win, room, LAT, 0 );

  for( ; k < TICKS; k++ )
    {
    int64_t P = (int64_t)k * ASP_TICK;
    a5tick_begin( &tk, P );
    while( ( w = a5tick_out( &tk ) ) )
      to_disk( w );
    while( ( w = a5tick_in( &tk ) ) )
      from_disk( w );
    a5tick_enter( &tk, 1 + (uint64_t)( ( P + ASP_TICK - 1 ) / LOOP ) );

    int n = make_adds( list, P );
    for( int i = 0; i < n; i++ )
      plain( list + i );
    CHECK( a5tick_add( &tk, list, n ) == 0 );

    int was = tk.out_shift;
    a5tick_play( &tk, out );
    CHECK( tk.out_shift >= was && a5tick_chip( &tk, a5tick_playing( &tk ) )->out_shift == tk.out_shift );
    for( int i = 0; i < 2 * ASP_TICK && was == tk.out_shift; i++ )
      heard &= out[i] == model[2 * ( ( P + LAT + i / 2 ) % LOOP ) + ( i & 1 )] >> was;
    }
  CHECK( heard );
  CHECK( tk.out_shift > 0 );

  /* a chip that is not held is refused, and nothing wraps round to another */
  list[0] = ( A5Add ){ .at = tk.P + LAT + 3 * ASP_TICK, .n = 1, .pcm = out, .ch = 2 };
  CHECK( a5tick_add( &tk, list, 1 ) == -1 );

  while( ( w = a5tick_flush( &tk ) ) )
    to_disk( w );
  CHECK( ! tk.on && ! a5tick_chip( &tk, a5tick_playing( &tk ) ) );
  CHECK( ! memcmp( disk, model, sizeof disk ) );

  /* the iterations on the file fall by one at the record head and nowhere else */
  int edges = 0;
  for( int i = 1; i < tk.chips; i++ )
    if( disk_iter[i] != disk_iter[i - 1] )
      edges += disk_iter[i] + 1 == disk_iter[i - 1] ? 1 : 100;
  CHECK( edges <= 1 );
  }

/* a loop position is found near the record head: a tick behind it at most, else ahead, in whatever lap */
static void near( void )
  {
  a5tick_init( &tk, LOOP, 0 );
  a5tick_begin( &tk, 5 * (int64_t)LOOP + 100 );
  CHECK( a5tick_near( &tk, 100 ) == tk.P );
  CHECK( a5tick_near( &tk, 101 ) == tk.P + 1 );
  CHECK( a5tick_near( &tk, 99 ) == tk.P - 1 );
  CHECK( a5tick_near( &tk, LOOP + 100 - ASP_TICK ) == tk.P - ASP_TICK );
  CHECK( a5tick_near( &tk, 99 - ASP_TICK + LOOP ) == tk.P - ASP_TICK - 1 + LOOP );
  }

/* the fade, the extremes and the window */
int main( void )
  {
  fades();
  extremes();
  window();
  near();
  printf( fails ? "%d FAILED\n" : "all tick tests passed\n", fails );
  return fails != 0;
  }
