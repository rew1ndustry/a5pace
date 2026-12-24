/* the tick's arithmetic on its own: the output fade against the floating point one it replaced */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asptank.h"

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

int main( void )
  {
  fades();
  extremes();
  printf( fails ? "%d FAILED\n" : "all tick tests passed\n", fails );
  return fails != 0;
  }
