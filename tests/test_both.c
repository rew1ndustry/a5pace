/* the parts of a two-way a5tream that decide, without sockets or clocks: the listener's buffer in blocks (a5ear), and
   what goes into the next packet (a5say) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5ear.h"
#include "a5say.h"

#define SAMPLES ( A5K_BLOCK * A5K_CH )
#define TICK ( A5EAR_TICK * SAMPLES )

static int bad;
static int32_t pcm[TICK];

#define CHECK( c )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( c ) )                                                                                                      \
      {                                                                                                                \
      printf( "FAIL line %d: %s\n", __LINE__, #c );                                                                    \
      bad++;                                                                                                           \
      }                                                                                                                \
    } while( 0 )

// a sample that can be worked out from its place, never 0 in its high bits
static int32_t sample( int64_t at )
  {
  uint32_t x = (uint32_t)at * 2654435761u;
  return (int32_t)( ( x >> 4 ) | 0x01000000 );
  }

// n blocks of it
static const int32_t *sound( uint32_t first, int n )
  {
  static int32_t s[A5K_MOST * SAMPLES];
  for( int i = 0; i < n * SAMPLES; i++ )
    s[i] = sample( (int64_t)first * SAMPLES + i );
  return s;
  }

// blocks arrive whole
static void arrive( A5Ear *e, uint32_t first, int n )
  {
  a5ear_put( e, first, n, 0, 0, sound( first, n ) );
  }

// is a block of the tick in pcm right (1), silent (0), or wrong (-1)
static int block_is( uint32_t tick, int b )
  {
  const int32_t *p = pcm + b * SAMPLES;
  int right = 1, silent = 1;
  for( int i = 0; i < SAMPLES; i++ )
    {
    right &= p[i] == sample( ( (int64_t)tick * A5EAR_TICK + b ) * SAMPLES + i );
    silent &= p[i] == 0;
    }
  return right ? 1 : silent ? 0 : -1;
  }

// order, holes, asking, and a late block
static void test_ear( void )
  {
  A5Ear *e = a5ear_new();
  A5EarSpan w[8];
  uint32_t tick;
  int missing;
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_WAIT );

  // begins in the middle of tick 10: heard from 11 on, 2 ticks from now
  a5ear_start( e, 10 * 60 + 7, 2, 2 );
  CHECK( a5ear_next( e ) == 9 );
  arrive( e, 11 * 60 + 30, 30 );
  arrive( e, 11 * 60, 10 );
  arrive( e, 12 * 60, 60 );

  // what is missing is asked for once it has settled, once, and then again after a while
  CHECK( a5ear_wants( e, 1000, 20, 100, w, 8 ) == 0 );
  CHECK( a5ear_wants( e, 1030, 20, 100, w, 8 ) == 1 && w[0].first == 11 * 60 + 10 && w[0].n == 20 );
  CHECK( a5ear_wants( e, 1060, 20, 100, w, 8 ) == 0 );
  a5ear_put( e, 11 * 60 + 10, 5, 0, 1, sound( 11 * 60 + 10, 5 ) );
  CHECK( a5ear_wants( e, 1140, 20, 100, w, 8 ) == 1 && w[0].first == 11 * 60 + 15 && w[0].n == 15 );

  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_HOLD );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_HOLD );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_PLAY && tick == 11 && missing == 15 );
  for( int b = 0; b < 60; b++ )
    CHECK( block_is( 11, b ) == ( b < 15 || b >= 30 ) );

  // too late: it is not heard, and the next tick is in its place
  arrive( e, 11 * 60 + 20, 1 );
  CHECK( a5ear_count( e ).late == 1 );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_PLAY && tick == 12 && missing == 0 && block_is( 12, 59 ) == 1 );

  // nothing came: silence of its length, and what comes after is in its place
  arrive( e, 14 * 60, 60 );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_GAP && tick == 13 && missing == 60 && block_is( 13, 0 ) == 0 );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_PLAY && tick == 14 && block_is( 14, 0 ) == 1 );

  a5ear_end( e, 15 * 60 );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_WAIT );
  A5EarCount c = a5ear_count( e );
  CHECK( c.out == c.played + c.gaps + c.holds + c.waits );
  a5ear_free( e );
  }

// a better block replaces a worse one, never the other way round
static void test_better( void )
  {
  A5Ear *e = a5ear_new();
  uint32_t tick;
  int missing;
  int32_t cut[SAMPLES];
  const int32_t *s = sound( 0, 2 );
  for( int i = 0; i < SAMPLES; i++ )
    cut[i] = (int32_t)( (uint32_t)s[i] & ~0u << 16 );
  a5ear_start( e, 0, 1, 1 );
  a5ear_put( e, 0, 1, 16, 0, cut );
  arrive( e, 0, 2 );
  a5ear_put( e, 1, 1, 16, 0, cut );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_HOLD );
  CHECK( a5ear_due( e, pcm, &tick, &missing ) == A5E_PLAY && missing == 58 );
  CHECK( block_is( 0, 0 ) == 1 && block_is( 0, 1 ) == 1 && block_is( 0, 2 ) == 0 );
  a5ear_free( e );
  }

// nothing of a tick is there: the buffer grows, and no tick is lost. it stops at its limit
static void test_grow( void )
  {
  A5Ear *e = a5ear_new();
  uint32_t tick, want = 0;
  int missing, played = 0;
  a5ear_start( e, 0, 2, 4 );
  for( int k = 0; k < 40; k++ )
    {
    // from tick 10 on, all comes 4 ticks later than it did
    int t = k < 10 ? k : k - 4;
    if( k < 10 || k >= 14 )
      arrive( e, (uint32_t)t * 60, 60 );
    if( a5ear_due( e, pcm, &tick, &missing ) == A5E_PLAY )
      {
      CHECK( tick >= want && block_is( tick, 0 ) == 1 && block_is( tick, 59 ) == 1 );
      want = tick + 1;
      played++;
      }
    }
  CHECK( a5ear_buffer( e ) == 4 );
  CHECK( played >= 28 );
  a5ear_free( e );
  }

// send all that fits in one tick at this speed, and give the bytes. everything that is sent must be right
static int64_t one_tick( A5Say *s, int64_t now, int64_t rate, int next, int most, int *least_bits, int *blocks )
  {
  static int32_t got[A5K_MOST * SAMPLES];
  A5SayLine l = { rate, next, 50, most, 32, 88 };
  A5SayPacket p;
  int64_t sent = 0;
  *least_bits = 32;
  *blocks = 0;
  for( int ms = 0; ms < 200; ms++ )
    while( sent <= rate * ms / 1000 && a5say_next( s, now + ms, &l, &p ) )
      {
      CHECK( ! a5pack_sound_open( p.data, p.len, p.n, got ) );
      const int32_t *src = sound( p.first, p.n );
      for( int i = 0; i < p.n * SAMPLES; i++ )
        if( got[i] != (int32_t)( (uint32_t)src[i] & ~0u << p.shift ) )
          {
          CHECK( ! "a sample is wrong" );
          break;
          }
      sent += (int64_t)p.len + 88;
      *blocks += p.n;
      if( 32 - p.shift < *least_bits )
        *least_bits = 32 - p.shift;
      }
  return sent;
  }

// the bits follow the line, and all goes out in its own tick
static void test_say( void )
  {
  A5Say *s = a5say_new();
  int bits[4], n;
  int64_t rate[4] = { 1000000, 200000, 100000, 1000000 }, now = 0;
  uint32_t t = 0;
  for( int r = 0; r < 4; r++ )
    {
    for( int k = 0; k < 10; k++, now += 200, t++ )
      {
      a5say_tick( s, sound( t * 60, 60 ), now );
      one_tick( s, now, rate[r], (int)t - 5, 32, &bits[r], &n );
      CHECK( a5say_waiting( s ) <= 20 );
      }
    CHECK( n >= 50 );
    }
  CHECK( bits[0] == 32 && bits[1] < bits[0] && bits[2] < bits[1] && bits[3] == 32 );
  CHECK( a5say_left_out( s ) == 0 && a5say_blocks( s ) == t * 60 );

  // idle: the fewest bits, whatever the line could do
  a5say_tick( s, sound( t * 60, 60 ), now );
  // (this sound is noise: 8 bits of it are 19200 bytes, and the heads of the packets come on top)
  int64_t sent = one_tick( s, now, 1000000, (int)t - 5, 8, &bits[0], &n );
  CHECK( sent < 24000 && n == 60 );

  // asked for again: those blocks, flagged, before anything new. what would come too late is not sent
  A5SayPacket p;
  A5SayLine l = { 1000000, (int)t - 3, 50, 32, 32, 88 };
  a5say_again( s, ( t - 1 ) * 60 + 5, 3 );
  a5say_again( s, ( t - 3 ) * 60, 3 );
  CHECK( a5say_waiting( s ) == 6 );
  CHECK( a5say_next( s, now, &l, &p ) && p.again && p.first == ( t - 1 ) * 60 + 5 );
  while( a5say_next( s, now, &l, &p ) )
    CHECK( p.again && p.first > ( t - 1 ) * 60 + 5 && p.first < ( t - 1 ) * 60 + 8 );
  CHECK( a5say_waiting( s ) == 0 );
  a5say_free( s );
  }

// a line too slow even for the fewest bits: some blocks are left out, and those sent are still in time
static void test_too_slow( void )
  {
  A5Say *s = a5say_new();
  int least, n, sum = 0;
  for( uint32_t t = 0; t < 40; t++ )
    {
    a5say_tick( s, sound( t * 60, 60 ), t * 200 );
    one_tick( s, t * 200, 20000, (int)t - 5, 32, &least, &n );
    sum += n;
    }
  CHECK( a5say_left_out( s ) > 0 && sum > 100 );
  CHECK( sum + a5say_left_out( s ) + a5say_waiting( s ) == 40 * 60 );
  a5say_free( s );
  }

int main( void )
  {
  test_ear();
  test_better();
  test_grow();
  test_say();
  test_too_slow();
  printf( bad ? "test_both: %d FAILED\n" : "test_both: ok\n", bad );
  return bad != 0;
  }
