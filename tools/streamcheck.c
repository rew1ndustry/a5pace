/* streamcheck: a known sound, and the proof that it came through (for testing a5tream)

     streamcheck make SECONDS [quiet=BITS]    the sound to stdout: each sample can be worked out from its place alone
     streamcheck check SOUND MAP              SOUND is what `a5tream hear --map MAP` wrote. every tick must be,
     sample for sample, the
                                              sender's tick that MAP names with its low bits cleared, or silence
                                              where MAP says so
     streamcheck map-only MAP                 the summary of MAP alone

   quiet: shift the sound right this many bits, to test on a real card without hearing it */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5tick.h"
#include "plat.h"

#define N ( ASP_TICK * 2 )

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
    fprintf( stderr, "streamcheck make SECONDS [quiet=BITS] | check SOUND MAP | map-only MAP\n" );
    return 2;
    }

  FILE *map = fopen( argv[only ? 2 : 3], "r" ), *f = only ? NULL : fopen( argv[2], "rb" );
  if( ! map || ( ! only && ! f ) )
    {
    fprintf( stderr, "streamcheck: cannot read\n" );
    return 2;
    }

  long long k, ticks = 0, played = 0, silent = 0, wrong = 0, full = 0, run = 0, longest = 0, moves = 0,
               by_bits[33] = { 0 };
  long long shift_map = -1;
  char what[8];
  unsigned tick;
  while( fscanf( map, "%lld %7s %u", &k, what, &tick ) == 3 )
    {
    int play = ! strcmp( what, "play" ), bad = 0;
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
    uint32_t any = 0;
    for( int i = 0; i < N; i++ )
      any |= (uint32_t)( got[i] = (int32_t)asp_ld32( b + 4 * i ) );
    if( ! play )
      bad = any != 0;
    else
      {
      int clear = 0;
      while( clear < 31 && ! ( any >> clear & 1 ) )
        clear++;
      make( tick, 0, want );
      for( int i = 0; i < N && ! bad; i++ )
        bad = got[i] != (int32_t)( (uint32_t)want[i] & ~0u << clear );
      by_bits[32 - clear]++;
      full += ! clear;
      }
    if( bad && wrong++ < 5 )
      printf( "tick %lld (%s %u) is wrong\n", k, what, tick );
    }

  int extra = ! only && fread( b, 1, 1, f ) == 1;
  printf(
      "ticks=%lld frames=%lld played=%lld silent=%lld longest_silence=%lld moves=%lld full=%lld wrong=%lld extra=%d\n",
      ticks, ticks * ASP_TICK, played, silent, longest, moves, full, wrong, extra );
  if( ! only )
    {
    printf( "bits:" );
    for( int i = 32; i > 0; i-- )
      if( by_bits[i] )
        printf( " %d:%lld", i, by_bits[i] );
    printf( "\n" );
    }
  return wrong || extra;
  }
