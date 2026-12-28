/* the parts of a5tream that decide: sealing, coding a tick, the listener's buffer, the throttle. no sockets, no
   clocks */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5chunk.h"
#include "a5jit.h"
#include "a5rate.h"
#include "a5seal.h"
#include "aspstore.h"

static int bad;

#define CHECK( what )                                                                                                  \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( what ) )                                                                                                   \
      {                                                                                                                \
      printf( "line %d: not so: %s\n", __LINE__, #what );                                                              \
      bad++;                                                                                                           \
      }                                                                                                                \
    } while( 0 )

// bytes as hex digits
static void hex( const unsigned char *p, int n, char *out )
  {
  for( int i = 0; i < n; i++ )
    sprintf( out + 2 * i, "%02x", p[i] );
  }

// against another implementation (python's cryptography, which is OpenSSL's), and then every kind of damage
static void test_seal( void )
  {
  static const struct
    {
    int n, clear;
    uint64_t number;
    const char *tag, *sha;
    } row[] = {
      { 114, 12, 0x4746454443424140ull, "4827f72f27bd0543710bfeb91b2ab692",
        "f906fc027ab63348512d2bfcb5cef5c0b3423e1fb0725fa27a896340120073ec" },
      { 0, 0, 0x1ull, "2c8bcc023498fb4795f009bc2b0bd49a",
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
      { 64, 20, 0x2ull, "4eaf6856a7c43f1debb9c39b00153861",
        "74507fd0b58e57401cccad6587dff5f1be870a36a8a5ec5fa61b6595c4703402" },
      { 1386, 20, 0x8000000000000005ull, "9978cd97631e5fc6c6286ba8a2976fd9",
        "fa4d707fdc5bb08de1852582bcca22f2243a7aab356272d9e8325682ba36d2e9" },
    };

  unsigned char key[32], b[1400], a[32], tag[16];
  char t[65];
  for( int i = 0; i < 32; i++ )
    {
    key[i] = (unsigned char)( 0x80 + i );
    a[i] = (unsigned char)( i * 5 + 1 );
    }

  for( int r = 0; r < 4; r++ )
    {
    int n = row[r].n;
    for( int i = 0; i < n; i++ )
      b[i] = (unsigned char)( i * 7 + 3 );
    a5seal_lock( key, row[r].number, a, (size_t)row[r].clear, b, (size_t)n, tag );
    hex( tag, 16, t );
    CHECK( ! strcmp( t, row[r].tag ) );
    asp_sha256_buf( b, (size_t)n, t );
    CHECK( ! strcmp( t, row[r].sha ) );

    tag[3] ^= 1;
    CHECK( a5seal_open( key, row[r].number, a, (size_t)row[r].clear, b, (size_t)n, tag ) );
    tag[3] ^= 1;
    CHECK( a5seal_open( key, row[r].number + 1, a, (size_t)row[r].clear, b, (size_t)n, tag ) );
    if( n )
      {
      b[n - 1] ^= 0x80;
      CHECK( a5seal_open( key, row[r].number, a, (size_t)row[r].clear, b, (size_t)n, tag ) );
      b[n - 1] ^= 0x80;
      a[0] ^= 1;
      CHECK( a5seal_open( key, row[r].number, a, (size_t)row[r].clear, b, (size_t)n, tag ) || ! row[r].clear );
      a[0] ^= 1;
      }
    CHECK( ! a5seal_open( key, row[r].number, a, (size_t)row[r].clear, b, (size_t)n, tag ) );
    int same = 1;
    for( int i = 0; i < n; i++ )
      same &= b[i] == (unsigned char)( i * 7 + 3 );
    CHECK( same );
    }

  a5seal_room( "room", "pass word", key );
  hex( key, 32, t );
  CHECK( ! strcmp( t, "86d1200e93cb58f1944ae59b8937da4dbed70bb198e4966ace377589a671bc78" ) );
  }

// a tick comes back exactly, with its low bits cleared and nothing else
static void test_chunk( void )
  {
  static int32_t in[ASP_TICK * 2], out[ASP_TICK * 2];
  static unsigned char b[A5CHUNK_BYTES];
  A5Chunk *c = a5chunk_new();
  uint32_t seed = 1, crc;
  for( int kind = 0; kind < 4; kind++ )
    {
    for( int i = 0; i < ASP_TICK * 2; i++ )
      {
      seed = seed * 1664525u + 1013904223u;
      in[i] = kind == 0   ? 0
              : kind == 1 ? (int32_t)seed
              : kind == 2 ? ( i / 200 % 2 ? INT32_MAX : INT32_MIN )
                          : (int32_t)seed >> 14;
      }

    size_t last = 0;
    for( int depth = A5CHUNK_MIN; depth <= 32; depth += 3 )
      {
      int shift = a5chunk_shift( in, depth, 32 );
      if( kind == 1 || kind == 2 )
        CHECK( shift == 32 - depth );
      if( kind == 3 )
        CHECK( shift == ( depth >= 18 ? 0 : 18 - depth ) );
      size_t n = a5chunk_code( c, in, shift, b, &crc );
      CHECK( n > 0 && n <= A5JIT_PIECE * A5JIT_PIECES );
      CHECK( n + 200 >= last );
      last = n;
      CHECK( ! a5chunk_decode( b, n, crc, out ) );
      int same = 1;
      for( int i = 0; i < ASP_TICK * 2; i++ )
        same &= out[i] == (int32_t)( (uint32_t)in[i] & ~0u << shift );
      CHECK( same );

      b[n / 2] ^= 0x10;
      CHECK( a5chunk_decode( b, n, crc, out ) && out[0] == 0 && out[ASP_TICK] == 0 );
      }
    }
  CHECK( a5chunk_shift( in, 32, 24 ) == 8 );
  a5chunk_free( c );
  }

static A5Jit *jit;
static unsigned char piece[A5JIT_PIECE], got[A5JIT_PIECE * A5JIT_PIECES];

// all of a tick of three pieces, but not `without`
static void arrive( uint32_t tick, int without )
  {
  A5JitHead h = { tick, tick * 3, A5JIT_PIECE * 2 + 7, 3 };
  for( int i = 0; i < 3; i++ )
    {
    memset( piece, (int)tick + i, sizeof piece );
    if( i != without )
      a5jit_put( jit, &h, i, 0, piece, i == 2 ? 7 : A5JIT_PIECE );
    }
  }

// the next tick out must be this
static void out_is( A5JitWhat want, uint32_t tick, int line )
  {
  A5JitHead h = { 0, 0, 0, 0 };
  A5JitWhat w = a5jit_due( jit, &h, got );
  int ok = w == want && ( w == A5J_WAIT || w == A5J_HOLD || h.tick == tick );
  if( ok && w == A5J_PLAY )
    ok = got[0] == (unsigned char)tick && got[A5JIT_PIECE * 2] == (unsigned char)( tick + 2 ) && h.crc == tick * 3;
  if( ! ok )
    {
    printf( "line %d: out came %d tick %u, not %d tick %u\n", line, w, h.tick, want, tick );
    bad++;
    }
  }

// the sum always holds: one tick out for each asked for
static void sum_holds( int64_t asked )
  {
  A5JitCount c = a5jit_count( jit );
  CHECK( c.out == asked && c.out == c.played + c.gaps + c.waits + c.holds );
  }

// loss, disorder and repair, a source that stops, a line that turns slow, a sender's clock that is fast, the end
static void test_jit( void )
  {
  jit = a5jit_new();
  A5JitWant w[8];
  int64_t asked = 0;
  out_is( A5J_WAIT, 0, __LINE__ );
  a5jit_start( jit, 100, 3 );
  arrive( 100, -1 );
  for( int i = 0; i < 3; i++ )
    out_is( A5J_HOLD, 0, __LINE__ );
  asked += 4;

  // out of order and twice, a hole, and a tick of which nothing came
  arrive( 102, 1 );
  arrive( 101, -1 );
  arrive( 101, -1 );
  arrive( 104, -1 );
  CHECK( a5jit_wants( jit, 1000, 20, 100, w, 8 ) == 0 );
  CHECK( a5jit_wants( jit, 1020, 20, 100, w, 8 ) == 2 );
  CHECK( w[0].tick == 102 && w[0].bits[0] == 2 && w[1].tick == 103 && w[1].bits[9] == 255 );
  CHECK( a5jit_wants( jit, 1100, 20, 100, w, 8 ) == 0 );
  CHECK( a5jit_wants( jit, 1121, 20, 100, w, 8 ) == 2 );
  arrive( 103, -1 );
  out_is( A5J_PLAY, 100, __LINE__ );
  out_is( A5J_PLAY, 101, __LINE__ );
  out_is( A5J_GAP, 102, __LINE__ );
  out_is( A5J_PLAY, 103, __LINE__ );
  out_is( A5J_PLAY, 104, __LINE__ );
  asked += 5;

  // a cut line: silence, and then the sound is in its right place again. ticks that were asked for and never came are
  // gaps too
  arrive( 124, 0 );
  CHECK( a5jit_wants( jit, 1300, 0, 100, w, 8 ) == 8 );
  for( int i = 0; i < 20; i++ )
    out_is( A5J_GAP, 105 + (uint32_t)i, __LINE__ );
  arrive( 125, -1 );
  out_is( A5J_PLAY, 125, __LINE__ );
  asked += 21;
  sum_holds( asked );

  // the source stops for 40 ticks, then goes on: all late. soon a new start on the newest, nothing heard twice
  uint32_t t = 126;
  for( int i = 0; i < 40; i++, asked++ )
    out_is( A5J_GAP, 126 + (uint32_t)i, __LINE__ );
  int n = 0, played = 0;
  uint32_t first = 0;
  for( ; n < 40; n++, asked++ )
    {
    A5JitHead h;
    arrive( t++, -1 );
    if( a5jit_due( jit, &h, got ) == A5J_PLAY && ! played++ )
      first = h.tick;
    }
  CHECK( first == 134 && played >= 28 );
  CHECK( a5jit_count( jit ).shifts == 1 );
  sum_holds( asked );

  // every second tick two late: a longer buffer, and then all is heard
  for( int i = 0; i < 80; i++, asked++, t++ )
    {
    A5JitHead h;
    if( t % 2 )
      arrive( t, -1 );
    else if( i > 5 )
      arrive( t - 5, -1 );
    if( i > 5 && ! ( t % 2 ) )
      arrive( t - 6, -1 );
    a5jit_due( jit, &h, got );
    }
  CHECK( a5jit_count( jit ).shifts == 2 );
  int64_t gaps = a5jit_count( jit ).gaps;
  for( int i = 0; i < 40; i++, asked++, t++ )
    {
    A5JitHead h;
    arrive( t % 2 ? t : t - 6, -1 );
    a5jit_due( jit, &h, got );
    }
  CHECK( a5jit_count( jit ).gaps == gaps );
  sum_holds( asked );

  // a sender whose clock is fast fills the buffer: ticks are left out, a few at a time
  a5jit_start( jit, 1000, 3 );
  for( int i = 0; i < 2000; i++, asked++ )
    {
    A5JitHead h;
    arrive( 1000 + (uint32_t)( i * 51 / 50 ), -1 );
    if( i % 50 == 49 )
      arrive( 1000 + (uint32_t)( i * 51 / 50 ) + 1, -1 );
    a5jit_due( jit, &h, got );
    CHECK( a5jit_ahead( jit ) < 10 );
    }
  CHECK( a5jit_count( jit ).skips >= 30 );
  sum_holds( asked );

  // the end
  a5jit_start( jit, 0, 1 );
  arrive( 0, -1 );
  a5jit_end( jit, 1 );
  out_is( A5J_HOLD, 0, __LINE__ );
  out_is( A5J_PLAY, 0, __LINE__ );
  out_is( A5J_WAIT, 0, __LINE__ );
  sum_holds( asked + 3 );

  // allowed to grow: a tick that is late once is waited for, and nothing is lost
  a5jit_start( jit, 0, 1 );
  a5jit_most( jit, 5 );
  arrive( 0, -1 );
  arrive( 2, -1 );
  out_is( A5J_HOLD, 0, __LINE__ );
  out_is( A5J_PLAY, 0, __LINE__ );
  out_is( A5J_HOLD, 0, __LINE__ );
  CHECK( a5jit_buffer( jit ) == 3 && a5jit_next( jit ) == 0 );
  arrive( 1, -1 );
  out_is( A5J_HOLD, 0, __LINE__ );
  out_is( A5J_PLAY, 1, __LINE__ );
  out_is( A5J_PLAY, 2, __LINE__ );
  a5jit_most( jit, 0 );

  // things that make no sense
  A5JitHead h = { 1, 0, 100, 2 };
  a5jit_start( jit, 0, 1 );
  CHECK( a5jit_put( jit, &h, 0, 0, piece, 100 ) == -1 );
  h.pieces = 1;
  CHECK( a5jit_put( jit, &h, 1, 0, piece, 100 ) == -1 );
  CHECK( a5jit_put( jit, &h, 0, 0, piece, 99 ) == -1 );
  CHECK( a5jit_put( jit, &h, 0, 0, piece, 100 ) == 1 );
  CHECK( a5jit_put( jit, &h, 0, 0, piece, 100 ) == 0 );
  a5jit_free( jit );
  }

// what a tick of a real take costs, about: 32 bits 1830 kbit/s, 24 1110, 16 380, 8 150
static size_t cost( void *user, int depth )
  {
  (void)user;
  int kbit = depth >= 24   ? 1110 + ( depth - 24 ) * 90
             : depth >= 16 ? 380 + ( depth - 16 ) * 91
                           : 150 + ( depth - 8 ) * 29;
  return (size_t)kbit * 25;
  }

typedef struct
  {
  double queue, sent, at_far_end;
  int64_t now;
  int ticks, skipped, worst, bits;
  } Line;

// play a line of this many kbit/s for some seconds, 10 ms at a time, with a router's queue of 400 ms before it
static void line_run( Line *l, A5Rate *r, int kbit, int seconds )
  {
  l->ticks = l->skipped = l->bits = l->worst = 0;
  static double waiting;
  for( int64_t end = l->now + seconds * 1000; l->now < end; l->now += 10 )
    {
    if( l->now % 200 == 0 )
      {
      int d = a5rate_depth( r, (size_t)waiting, 900, cost, NULL );
      l->ticks++;
      l->skipped += ! d;
      l->bits += d;
      if( d )
        waiting += (double)cost( NULL, d );
      }

    double go = (double)r->rate / 100, drain = kbit * 1.25;
    if( go > waiting )
      go = waiting;
    waiting -= go;
    l->sent += go;
    l->queue += go;
    if( l->queue > kbit * 50.0 )
      l->queue = kbit * 50.0;
    if( drain > l->queue )
      drain = l->queue;
    l->queue -= drain;
    l->at_far_end += drain;

    int held = (int)( l->queue / ( kbit * 0.125 ) );
    if( held > l->worst )
      l->worst = held;
    if( l->now % 100 == 0 )
      a5rate_report( r, l->now, (uint32_t)( l->sent / 1000 ), (uint32_t)( ( l->at_far_end + l->queue ) / 1000 ),
                     (uint32_t)l->at_far_end, 30 + held );
    }
  }

// it finds the line's speed, follows it down at once and up again, and does not fill the queue on the way
static void test_rate( void )
  {
  A5Rate r;
  Line l;
  memset( &l, 0, sizeof l );
  a5rate_start( &r, 0, 1000, 0 );
  line_run( &l, &r, 10000, 15 );
  CHECK( r.depth == 32 && ! l.skipped );

  line_run( &l, &r, 600, 10 );
  line_run( &l, &r, 600, 30 );
  printf( "600 kbit/s: %d bits on average, %d of %d ticks left out, held up %d ms at worst\n", l.bits / l.ticks,
          l.skipped, l.ticks, l.worst );
  CHECK( l.bits / l.ticks >= 14 && l.bits / l.ticks <= 18 && l.skipped == 0 && l.worst < 300 );

  line_run( &l, &r, 200, 10 );
  line_run( &l, &r, 200, 30 );
  printf( "200 kbit/s: %d bits on average, %d of %d ticks left out, held up %d ms at worst\n", l.bits / l.ticks,
          l.skipped, l.ticks, l.worst );
  CHECK( l.bits / l.ticks >= 8 && l.skipped < l.ticks / 4 );

  line_run( &l, &r, 10000, 40 );
  CHECK( r.depth == 32 && ! l.skipped );

  // a radio that loses 15 in 100 whatever is sent, on a line with room: soon it stops sending less for that
  a5rate_start( &r, l.now, 1000, 0 );
  uint32_t high = 0, count = 0;
  for( int i = 0; i < 600; i++, l.now += 100 )
    {
    high += 100;
    count += 85;
    a5rate_report( &r, l.now, high, count, count * 1200, 30 );
    }
  CHECK( r.usual >= 100 && r.rate > 1000 * 125 );

  memset( &l, 0, sizeof l );
  a5rate_start( &r, 0, 1000, 0 );
  line_run( &l, &r, 10000, 40 );
  a5rate_most( &r, 500 );
  line_run( &l, &r, 10000, 10 );
  CHECK( r.rate == 500 * 125 && r.depth <= 16 && r.depth >= 12 );
  }

int main( void )
  {
  test_seal();
  test_chunk();
  test_jit();
  test_rate();
  if( ! bad )
    printf( "stream: sealing, coding, the buffer and the throttle are right\n" );
  return bad != 0;
  }
