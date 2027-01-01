/* streamcheck: a known sound, and the proof that it came through (for testing a5tream)

     streamcheck make SECONDS [quiet=BITS]    the sound to stdout: each sample can be worked out from its place alone
     streamcheck check SOUND MAP [quiet=BITS] SOUND is what `a5tream hear --map MAP` or `a5tream both --map MAP` wrote.
                                              every tick must be, sample for sample, the sender's tick that MAP names
                                              with its low bits cleared, or silence where MAP says so. the map of
                                              `both` has a fourth field, the blocks of the tick that were missing:
                                              each block of a played tick is then checked by itself, and the silent
                                              ones must number just that
     streamcheck map-only MAP                 the summary of MAP alone

   quiet: shift the sound right this many bits, to test on a real card without hearing it. check: of the sender */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5tick.h"
#include "plat.h"

#define N ( ASP_TICK * 2 )
#define BLOCKS 60 /* in a tick, as `both` counts them */
#define BLOCK_N ( N / BLOCKS ) /* samples in a block */

// how many low bits are 0 in all of these samples, 31 at most. -1: they are all silent
static int cleared( const int32_t *pcm, int n )
  {
  uint32_t any = 0;
  int low = 0;

  for( int i = 0; i < n; i++ )
    any |= (uint32_t)pcm[i];

  if( ! any )
    return -1;

  while( low < 31 && ! ( any >> low & 1 ) )
    low++;

  return low;
  }

// are these samples those of the source with their low bits cleared?
static int same( const int32_t *got, const int32_t *want, int n, int low )
  {
  for( int i = 0; i < n; i++ )
    if( got[i] != (int32_t)( (uint32_t)want[i] & ~0u << low ) )
      return 0;

  return 1;
  }

// mix the bits of a number up
static uint32_t scramble( uint64_t x )
  {
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdull;
  x ^= x >> 33;
  x *= 0xc4ceb9fe1a85ec53ull;
  return (uint32_t)( x >> 32 );
  }

// a triangle wave, -2^27 to 2^27
static int32_t wave( int64_t at, int period )
  {
  int64_t p = at % period * 4, h = period;
  int64_t v = p < h ? p : p < 3 * h ? 2 * h - p : p - 4 * h;
  return (int32_t)( v * ( 1 << 27 ) / h );
  }

// one tick: three notes, a slow swell, and noise in the low bits, about as hard to code as a real take
static void make( uint32_t tick, int quiet, int32_t *pcm )
  {
  for( int i = 0; i < ASP_TICK; i++ )
    {
    int64_t at = (int64_t)tick * ASP_TICK + i;
    int64_t v = (int64_t)wave( at, 218 ) + wave( at, 291 ) + wave( at, 367 ) / 2;
    int64_t swell = 40 + at / 480 % 60;
    for( int c = 0; c < 2; c++ )
      {
      int32_t noise = (int32_t)scramble( (uint64_t)at * 2 + (uint64_t)c ) >> 18;
      pcm[2 * i + c] = (int32_t)( v * swell / 100 / ( c + 1 ) + noise ) >> quiet;
      }
    }
  }

int main( int argc, char **argv )
  {
  static int32_t want[N], got[N];
  static unsigned char b[N * 4];
  if( argc >= 3 && ! strcmp( argv[1], "make" ) )
    {
    int quiet = argc > 3 && ! strncmp( argv[3], "quiet=", 6 ) ? atoi( argv[3] + 6 ) : 0;
    for( uint32_t t = 0; t < (uint32_t)atoi( argv[2] ) * 5; t++ )
      {
      make( t, quiet, want );
      for( int i = 0; i < N; i++ )
        asp_st32( b + 4 * i, (uint32_t)want[i] );
      if( fwrite( b, 1, sizeof b, stdout ) != sizeof b )
        return 1;
      }
    return 0;
    }

  int only = argc == 3 && ! strcmp( argv[1], "map-only" );
  if( ! only && ( argc < 4 || strcmp( argv[1], "check" ) ) )
    {
    fprintf( stderr, "streamcheck make SECONDS [quiet=BITS] | check SOUND MAP [quiet=BITS] | map-only MAP\n" );
    return 2;
    }

  FILE *map = fopen( argv[only ? 2 : 3], "r" ), *f = only ? NULL : fopen( argv[2], "rb" );
  if( ! map || ( ! only && ! f ) )
    {
    fprintf( stderr, "streamcheck: cannot read\n" );
    return 2;
    }

  int quiet = ! only && argc > 4 && ! strncmp( argv[4], "quiet=", 6 ) ? atoi( argv[4] + 6 ) : 0;
  long long k, ticks = 0, played = 0, silent = 0, wrong = 0, full = 0, run = 0, longest = 0, moves = 0,
               by_bits[33] = { 0 }, holes = 0;
  long long shift_map = -1;
  int by_block = 0;
  char what[8], line[80];
  unsigned tick;

  while( fgets( line, sizeof line, map ) )
    {
    int missing = 0, fields = sscanf( line, "%lld %7s %u %d", &k, what, &tick, &missing );

    if( fields < 3 )
      break;

    int play = ! strcmp( what, "play" ), bad = 0;

    by_block |= fields == 4;
    ticks++;

    if( play )
      {
      played++;
      run = 0;
      if( shift_map >= 0 && k - (long long)tick != shift_map )
        moves++;
      shift_map = k - (long long)tick;
      }
    else
      {
      silent++;
      if( played && ++run > longest )
        longest = run;
      }

    if( only )
      continue;

    if( fread( b, 1, sizeof b, f ) != sizeof b )
      {
      printf( "the sound ends at tick %lld, before the map does\n", k );
      return 1;
      }

    for( int i = 0; i < N; i++ )
      got[i] = (int32_t)asp_ld32( b + 4 * i );

    if( ! play )
      bad = cleared( got, N ) >= 0;
    else if( fields == 3 )
      {
      int low = cleared( got, N );

      low = low < 0 ? 31 : low;
      make( tick, quiet, want );
      bad = ! same( got, want, N, low );
      by_bits[32 - low]++;
      full += ! low;
      }
    else
      {
      /* each block has a mask of its own, or is not there */
      int whole = 0, gone = 0;

      make( tick, quiet, want );

      for( int x = 0; x < BLOCKS; x++ )
        {
        int low = cleared( got + x * BLOCK_N, BLOCK_N );

        if( low < 0 )
          {
          gone++;
          continue;
          }

        bad |= ! same( got + x * BLOCK_N, want + x * BLOCK_N, BLOCK_N, low );
        by_bits[32 - low]++;
        whole += ! low;
        }

      bad |= gone != missing;
      holes += gone;
      full += whole == BLOCKS;
      }

    if( bad && wrong++ < 5 )
      printf( "tick %lld (%s %u) is wrong\n", k, what, tick );
    }

  int extra = ! only && fread( b, 1, 1, f ) == 1;
  printf(
      "ticks=%lld frames=%lld played=%lld silent=%lld longest_silence=%lld moves=%lld full=%lld wrong=%lld extra=%d\n",
      ticks, ticks * ASP_TICK, played, silent, longest, moves, full, wrong, extra );

  if( by_block && ! only )
    printf( "missing_blocks=%lld\n", holes );
  if( ! only )
    {
    printf( by_block ? "block_bits:" : "bits:" );
    for( int i = 32; i > 0; i-- )
      if( by_bits[i] )
        printf( " %d:%lld", i, by_bits[i] );
    printf( "\n" );
    }
  return wrong || extra;
  }
