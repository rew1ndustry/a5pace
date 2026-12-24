#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "gate.h"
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

static unsigned rs = 5;

/* repeatable noise, -1 .. 1 */
static double rnd( void )
  {
  rs = rs * 1664525u + 1013904223u;
  return ( (int)( rs >> 8 ) & 0xffff ) / 32768.0 - 1;
  }

/* learn a noise floor, then a burst of a sine; does the gate open? */
static int opens( double hz, double dbfs, double lowcut, int strict )
  {
  AspGate *g = asp_gate_new( NULL, NULL );
  asp_gate_set_lowcut( g, lowcut );
  asp_gate_set_strict( g, strict );

  int32_t b[2 * ASP_TICK];
  int64_t t = 0;
  int found = 0;
  double amp = 2147483648.0 * pow( 10, dbfs / 20 ), nz = 2147483648.0 * pow( 10, -95.0 / 20 );

  for( int tick = 0; tick < 12; tick++ )
    {
    for( int i = 0; i < ASP_TICK; i++, t++ )
      {
      /* a smooth burst, 0.4 s: abrupt edges would be broadband clicks whatever the pitch */
      double w = tick >= 6 && tick < 8 ? 0.5 - 0.5 * cos( 2 * M_PI * ( t - 6 * ASP_TICK ) / ( 2.0 * ASP_TICK ) ) : 0;
      double burst = w * amp * sin( 2 * M_PI * hz * t / 48000.0 );
      for( int ch = 0; ch < 2; ch++ )
        b[2 * i + ch] = (int32_t)( rnd() * nz + burst );
      }

    if( asp_gate_scan( g, b, ASP_TICK ) < ASP_TICK && tick >= 6 )
      found = 1;
    }

  asp_gate_free( g );
  return found;
  }

/* fill a tick with noise at the given level; below -190 dBFS it is exact digital silence */
static void fill( int32_t *b, double dbfs )
  {
  double nz = dbfs < -190 ? 0 : 2147483648.0 * pow( 10, dbfs / 20 );

  for( int i = 0; i < 2 * ASP_TICK; i++ )
    b[i] = (int32_t)( rnd() * nz );
  }

/* run ticks of one level through the gate; returns how many of them left either channel open */
static int run( AspGate *g, double dbfs, int ticks )
  {
  int32_t b[2 * ASP_TICK];
  int open = 0;

  for( int t = 0; t < ticks; t++ )
    {
    fill( b, dbfs );
    asp_gate_scan( g, b, ASP_TICK );
    open += asp_gate_active( g, 0 ) || asp_gate_active( g, 1 );
    }

  return open;
  }

/* digital silence is not a noise floor: neither the first learning nor the later adapting may take it as one */
static void digital_silence( void )
  {
  AspGate *g = asp_gate_new( NULL, NULL );

  /* silence first: nothing is learnt until there is input, and the noise that follows is the floor */
  CHECK( run( g, -200, 20 ) == 0 );
  CHECK( ! asp_gate_learnt( g ) );
  run( g, -89, 5 );
  CHECK( asp_gate_learnt( g ) );
  CHECK( run( g, -89, 50 ) == 0 );

  /* silence after a good learn leaves the floor where it was */
  CHECK( run( g, -200, 50 ) == 0 );
  CHECK( run( g, -89, 50 ) <= 2 );

  /* and sound still opens it */
  CHECK( run( g, -40, 2 ) > 0 );
  asp_gate_free( g );

  /* an open gate still closes when the input turns to digital silence */
  g = asp_gate_new( NULL, NULL );
  run( g, -89, 10 );
  CHECK( run( g, -40, 2 ) > 0 );
  run( g, -200, 3 );
  CHECK( run( g, -200, 10 ) == 0 );
  asp_gate_free( g );
  }

/* the switch's fade: a dc step on the left is muted, then the sound comes back on a straight line, 0 to 1023 of 1024, and
   is then itself again. the sound is a full scale square of both signs, so any step in the fade would show whole.
   the right has no step, and must come through untouched */
static void switch_fade( void )
  {
  enum
    {
    TICKS = 8,
    LEN = 1024
    };
  static int32_t in[TICKS][2 * ASP_TICK], out[TICKS][2 * ASP_TICK];
  AspGate *g = asp_gate_new( NULL, NULL );

  for( int t = 0; t < TICKS; t++ )
    {
    for( int i = 0; i < ASP_TICK; i++ )
      {
      int32_t square = i / 24 % 2 ? INT32_MIN : INT32_MAX;
      in[t][2 * i] = t == 0 ? 1 << 30 : square;
      in[t][2 * i + 1] = square - ( square > 0 ? i : -i );
      }
    memcpy( out[t], in[t], sizeof out[t] );
    asp_gate_switch( g, out[t], t ? out[t - 1] : NULL, ASP_TICK, t == 0 );
    }
  asp_gate_free( g );

  /* the first sample heard after the mute is number 1 of the fade: number 0 is silent */
  const int32_t *x = in[0], *y = out[0];
  int64_t n = TICKS * ASP_TICK, first = ASP_TICK, wrong = 0;
  while( first < n && y[2 * first] == 0 )
    first++;
  CHECK( first > ASP_TICK && first + 2 * LEN < n );

  for( int64_t i = first; i < n; i++ )
    {
    int64_t k = i - first + 1;
    int64_t want = k < LEN ? (int64_t)x[2 * i] * k / LEN : x[2 * i];
    wrong += y[2 * i] != want;
    }
  CHECK( wrong == 0 );

  wrong = 0;
  for( int64_t i = 0; i < n; i++ )
    wrong += y[2 * i + 1] != x[2 * i + 1];
  CHECK( wrong == 0 );
  }

/* which sounds open the gate, with and without the low cut */
int main( void )
  {
  digital_silence();
  switch_fade();
  CHECK( opens( 440, -50, 30, 0 ) && opens( 440, -50, 190, 1 ) ); /* a note opens it, with or without the options */
  CHECK( opens( 80, -50, 30, 0 ) ); /* a bump at 80 Hz opens the old gate ... */
  CHECK( ! opens( 80, -50, 190, 0 ) &&
         ! opens( 80, -50, 190, 1 ) ); /* ... and not one told the lowest note is 190 Hz */
  CHECK( opens( 80, -35, 30, 0 ) && ! opens( 80, -35, 190, 1 ) &&
         ! opens( 120, -30, 190, 1 ) ); /* a loud bump: mostly below the range, so no */
  CHECK( opens( 440, -62, 190, 1 ) ); /* a quiet note still does */
  CHECK( opens( 2000, -55, 190, 1 ) ); /* and a high one */
  CHECK( ! opens( 440, -200, 190, 1 ) ); /* silence does not */
  printf( fails ? "%d FAILED\n" : "all gate tests passed\n", fails );
  return fails != 0;
  }
