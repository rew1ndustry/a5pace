/* a5pack: every packet by itself gives back exactly the sound it was given, less the bits that were cleared, and the
   low bits sent later make it whole */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5pack.h"

#define SAMPLES ( A5K_BLOCK * A5K_CH )

static int fails;
#define CHECK( x )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( x ) )                                                                                                      \
      {                                                                                                                \
      printf( "FAIL %s:%d %s\n", __FILE__, __LINE__, #x );                                                             \
      fails++;                                                                                                         \
      }                                                                                                                \
    } while( 0 )

static uint32_t seed = 1;

// 32 bits that look random, the same every run
static uint32_t noise( void )
  {
  seed ^= seed << 13;
  seed ^= seed >> 17;
  seed ^= seed << 5;
  return seed;
  }

// a minute's worth of cases in little: kind 0 noise at full scale, 1 quiet noise, 2 a slow wave with noise, 3 silence,
// 4 the two ends of the scale
static void make( int kind, int32_t *pcm, int n )
  {
  int32_t at = 0;
  for( int i = 0; i < n * SAMPLES; i++ )
    {
    uint32_t r = noise();
    at += ( i / 97 % 2 ? 1 : -1 ) * 3000000;
    pcm[i] = kind == 0   ? (int32_t)r
             : kind == 1 ? (int32_t)( r >> 20 ) - 2048
             : kind == 2 ? at + (int32_t)( r >> 22 )
             : kind == 3 ? 0
             : r & 1     ? INT32_MIN
                         : INT32_MAX;
    }
  }

// all of n blocks through packets at one shift, then the low bits in two steps
static void round_trip( int kind, int shift )
  {
  static int32_t in[A5K_MOST * SAMPLES], out[A5K_MOST * SAMPLES], low[A5K_MOST * SAMPLES];
  static unsigned char b[A5K_MOST * A5K_BYTES];
  make( kind, in, A5K_MOST );

  for( int at = 0, took; at < A5K_MOST; at += took )
    {
    memset( b, 0xee, sizeof b );
    size_t len = a5pack_sound( in + at * SAMPLES, A5K_MOST - at, shift, b, &took );
    CHECK( len > 0 && len <= A5PACK_ROOM && took >= 1 && took <= A5K_MOST - at );
    if( ! len )
      return;
    CHECK( b[A5PACK_ROOM] == 0xee );
    CHECK( ! a5pack_sound_open( b, len, took, out + at * SAMPLES ) );
    }

  int same = 1;
  for( int i = 0; i < A5K_MOST * SAMPLES; i++ )
    same &= (uint32_t)out[i] == ( (uint32_t)in[i] & ~0u << shift );
  CHECK( same );

  for( int from = shift; from > 0; )
    {
    int to = from == shift ? from / 2 : 0;
    size_t len = a5pack_low( in, A5K_MOST, from, to, b );
    CHECK( len == A5PACK_LOW( A5K_MOST, from - to ) );
    CHECK( ! a5pack_low_open( b, len, A5K_MOST, from, to, low ) );
    uint32_t stray = 0;
    for( int i = 0; i < A5K_MOST * SAMPLES; i++ )
      {
      stray |= (uint32_t)low[i] & ~( ( ~0u << to ) & ~( ~0u << from ) );
      out[i] |= low[i];
      }
    CHECK( ! stray );
    from = to;
    }
  CHECK( ! memcmp( in, out, sizeof in ) );
  }

// what is not right is refused, and is silence
static void test_damage( void )
  {
  static int32_t in[4 * SAMPLES], out[A5K_MOST * SAMPLES];
  unsigned char b[A5PACK_ROOM];
  int took;
  make( 2, in, 4 );
  size_t len = a5pack_sound( in, 4, 16, b, &took );
  CHECK( len && took > 1 );
  CHECK( a5pack_sound_open( b, len, took - 1, out ) );
  CHECK( a5pack_sound_open( b, len, took + 1, out ) );
  CHECK( a5pack_sound_open( b, len / 2, took, out ) );
  CHECK( a5pack_sound_open( b, 0, took, out ) );
  CHECK( a5pack_sound_open( b, len, 0, out ) );

  b[len / 2] ^= 4;
  out[0] = 1;
  CHECK( a5pack_sound_open( b, len, took, out ) && out[0] == 0 );
  CHECK( a5pack_low_open( b, A5PACK_LOW( 1, 8 ) - 1, 1, 8, 0, out ) );
  CHECK( a5pack_low_open( b, A5PACK_LOW( 1, 8 ), 1, 8, 8, out ) );
  CHECK( a5pack_low_open( b, A5PACK_LOW( 1, 8 ), 1, 32, 24, out ) );
  }

// bits counted from the peak, with a floor
static void test_shift( void )
  {
  static int32_t pcm[SAMPLES];
  CHECK( a5pack_shift( pcm, 1, 8, 32 ) == 0 );
  pcm[5] = 0x00ffffff;
  CHECK( a5pack_shift( pcm, 1, 8, 32 ) == 17 );
  CHECK( a5pack_shift( pcm, 1, 32, 32 ) == 0 );
  CHECK( a5pack_shift( pcm, 1, 32, 24 ) == 8 );
  pcm[7] = INT32_MIN;
  CHECK( a5pack_shift( pcm, 1, 8, 32 ) == 24 );
  }

int main( void )
  {
  for( int kind = 0; kind < 5; kind++ )
    for( int shift = 0; shift < 32; shift++ )
      round_trip( kind, shift );
  test_damage();
  test_shift();
  printf( fails ? "test_pack: %d failed\n" : "test_pack: ok\n", fails );
  return fails != 0;
  }
