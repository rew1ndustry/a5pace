#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include "aspengine.h"
#include "reader.h"
#include "takefile.h"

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

#define LOOP 20011
static int64_t model[LOOP * 2];

/* write samples to a raw 32-bit file, low byte first */
static void wr( const char *path, const int32_t *p, int64_t n, int ch )
  {
  FILE *f = fopen( path, "wb" );
  for( int64_t i = 0; i < n * ch; i++ )
    {
    unsigned char b[4];

    uint32_t v = (uint32_t)p[i];
    b[0] = v;
    b[1] = v >> 8;
    b[2] = v >> 16;
    b[3] = v >> 24;
    fwrite( b, 1, 4, f );
    }
  fclose( f );
  }

/* n frames of repeatable noise */
static int32_t *mk( int64_t n, int ch, unsigned seed )
  {
  int32_t *p = malloc( (size_t)n * ch * 4 );
  unsigned x = seed;
  for( int64_t i = 0; i < n * ch; i++ )
    {
    x = x * 1664525u + 1013904223u;
    p[i] = (int32_t)( x ^ ( x << 7 ) );
    }
  return p;
  }

/* a sample at a level, done the plain way (99 is off) */
static int64_t lv( int64_t x, int lev )
  {
  return lev == 99 ? 0 : lev >= 0 ? x >> lev : x * ( 1 << -lev );
  }

/* add a take to the model loop, or with sign -1 take it out */
static void mput( const int32_t *p, int64_t n, int ch, int64_t pos0, int sign, AspPlace pl )
  {
  for( int64_t i = 0; i < n; i++ )
    {
    int64_t a = p[i * ch], b = ch > 1 ? p[i * ch + 1] : p[i * ch], s0 = pl.flip ? b : a, s1 = pl.flip ? a : b,
            at = ( pos0 + i ) % LOOP;
    model[2 * at] += sign * lv( s0, pl.l );
    model[2 * at + 1] += sign * lv( s1, pl.r );
    }
  }

static int32_t hv( int64_t n ) /* a sample that can be had again from its number, so a long take needs no buffer */
  {
  uint64_t x = (uint64_t)n * 0x9E3779B97F4A7C15ull;
  x ^= x >> 29;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 32;
  return (int32_t)x;
  }

/* is the whole tank what the model says */
static int same( AspTank *t )
  {
  static int64_t g[LOOP * 2];
  return ! asp_tank_get( t, 0, LOOP, g ) && ! memcmp( g, model, sizeof model );
  }

#define NCH ( ( LOOP + ASP_TICK - 1 ) / ASP_TICK )
static int64_t cm[NCH][2 * ASP_TICK]; /* the loop as chips, for the chip path */

/* is every chip what the model says */
static int csame( void )
  {
  for( int k = 0; k < NCH; k++ )
    {
    int64_t cf = k + 1 == NCH ? LOOP - (int64_t)k * ASP_TICK : ASP_TICK;
    if( memcmp( cm[k], model + 2 * (int64_t)k * ASP_TICK, (size_t)cf * 16 ) )
      return 0;
    }
  return 1;
  }

/* visit the chips in the order given (cycling) until the job says done; returns the visits made, or -1 if it failed
   or never finished */
static int visits( AspJob *j, const int *order, int n, int64_t *cost )
  {
  for( int v = 0; v < 100000; v++ )
    {
    int rc = asp_job_chip( j, LOOP, (uint32_t)order[v % n], cm[order[v % n]], cost );
    if( rc < 0 )
      return -1;
    if( rc == 1 )
      return v + 1;
    }
  return -1;
  }

/* does every chip of the tank read back good by the stream, crc and all, with this log point on it */
static int stamped( AspTank *t, uint64_t seq )
  {
  static int64_t m[2 * ASP_TICK];
  AspChipHead h;
  for( uint32_t k = 0; k < asp_tank_chips( t ); k++ )
    if( asp_tank_chip_read( t, k, &h, m ) || h.f.seq != seq )
      return 0;
  return 1;
  }

/* a job read ahead by the thread gives, visit by visit, just what it gives when it is read here. returns how the last visit
   ended (1 done, -1 failed), or 0 if they differed */
static int ahead_same( const char *path, int64_t loop )
  {
  static int32_t pa[2 * ASP_TICK], pb[2 * ASP_TICK];
  AspPlace off = ASP_PLACE_OFF, on = { 1, 2, 0, 0, 0, 0 };
  AspReader *r = asp_reader_start();
  AspJob *here = asp_job_open( path, 12345, 0, -1, off, -1, on, -1 );
  AspJob *there = asp_job_open( path, 12345, 0, -1, off, -1, on, -1 );
  AspJob *left = asp_job_open( path, 12345, 0, -1, off, -1, on, -1 );
  uint32_t chips = (uint32_t)( ( loop + ASP_TICK - 1 ) / ASP_TICK ), k = asp_job_first_chip( here, loop );
  AspAhead *a = asp_ahead_open( r, there, loop, k ), *b = asp_ahead_open( r, left, loop, k );
  int rc = 0, good = a && b;

  for( int i = 0; good && ! rc && i < 1000; i++, k = ( k + 1 ) % chips )
    {
    A5Add da = { 0 }, db = { 0 };
    asp_reader_rest( r, i % 3 == 0 ); /* what is waited for is read even in a rest */
    if( asp_job_wants( here, loop, k ) )
      rc = asp_job_cell( here, loop, k, pa, 2 * ASP_TICK, &da, NULL );
    good = asp_ahead_next( a, pb, &db ) == rc;
    if( rc >= 0 )
      good = good && da.n == db.n && da.at == db.at && da.ch == db.ch &&
             ! memcmp( &da.from, &db.from, sizeof da.from ) && ! memcmp( &da.to, &db.to, sizeof da.to ) &&
             ! memcmp( pa, pb, (size_t)( da.n * da.ch ) * 4 );
    }

  asp_ahead_close( a );
  asp_ahead_close( b ); /* one is let go before its end */
  asp_reader_stop( r );
  asp_job_free( here );
  return good ? rc : 0;
  }

/* jobs and moves against a plain model of the loop, sample for sample */
int main( void )
  {
  char dir[] = "/tmp/aspjob_testXXXXXX", p[300], e[ASP_ERR], cmd[600], f1[300], f2[300];
  if( ! mkdtemp( dir ) )
    return 1;

    {
    char x[300];
    snprintf( x, sizeof x, "%s/cfg", dir );
    setenv( "XDG_CONFIG_HOME", x, 1 );
    }

  snprintf( p, sizeof p, "%s/s", dir );
  AspStore *s = asp_create( p, "{\"name\":\"j\"}", e );
  snprintf( p, sizeof p, "%s/l.d64", dir );
  AspTank *t = asp_tank_create( p, LOOP, 48000, e, sizeof e );
  snprintf( f1, sizeof f1, "%s/a.d32", dir );
  snprintf( f2, sizeof f2, "%s/b.d32", dir );

  int32_t *S = mk( 30000, 2, 5 ); /* a stereo take, longer than the loop */
  wr( f1, S, 30000, 2 );
  AspTake a;
  CHECK( asp_take_add_d32( s, 1, 0, f1, 2, 48000, "off", 0, &a ) == 0 );

  int32_t *M = mk( 9000, 1, 6 ); /* a mono take */
  wr( f2, M, 9000, 1 );
  AspTake b;
  CHECK( asp_take_add_d32( s, 1, 1, f2, 1, 48000, "off", 0, &b ) == 0 );
  CHECK( b.channels == 1 );

  AspPlace OFF = ASP_PLACE_OFF, st00 = { 0, 0, 0 }, sw = { 2, 1, 1 }, c11 = { 1, 1, 0 }, hl = { 0, ASP_LEV_OFF, 0 },
           hr = { ASP_LEV_OFF, 0, 0 };

  CHECK( asp_move_take( t, s, a.id, -1, 0, -1, OFF, st00 ) == 0 );
  mput( S, 30000, 2, 0, 1, st00 );
  CHECK( same( t ) );

  CHECK( asp_move_take( t, s, a.id, -1, 0, -1, st00, sw ) == 0 );
  mput( S, 30000, 2, 0, -1, st00 );
  mput( S, 30000, 2, 0, 1, sw );
  CHECK( same( t ) ); /* swapped channels, new levels */

  CHECK( asp_move_take( t, s, b.id, -1, 0, -1, OFF, c11 ) == 0 );
  mput( M, 9000, 1, 48000, 1, c11 );
  CHECK( same( t ) ); /* mono in the middle */

  CHECK( asp_move_take( t, s, b.id, -1, 0, -1, c11, hl ) == 0 );
  mput( M, 9000, 1, 48000, -1, c11 );
  mput( M, 9000, 1, 48000, 1, hl );
  CHECK( same( t ) );

  CHECK( asp_move_take( t, s, b.id, -1, 0, -1, hl, hr ) == 0 );
  mput( M, 9000, 1, 48000, -1, hl );
  mput( M, 9000, 1, 48000, 1, hr );
  CHECK( same( t ) );

    /* a conversion: the stereo take was fed live as stereo, and is replaced by its left channel as mono */
    {
    AspJob *j = asp_job_take( s, a.id, 0, -1, sw, -1, c11, 0 );
    CHECK( j && asp_jobs_run( t, &j, 1, 41 ) == 0 );
    CHECK( asp_job_cells_left( j, LOOP ) == 0 && stamped( t, 41 ) );
    asp_job_free( j );
    mput( S, 30000, 2, 0, -1, sw );
    int32_t *ml = malloc( 30000 * 4 );
    for( int i = 0; i < 30000; i++ )
      ml[i] = S[2 * i];
    mput( ml, 30000, 1, 0, 1, c11 );
    free( ml );
    CHECK( same( t ) );
    }

    /* an explicit mix: gain and pan in bit shifts, exact to take out again; a stereo take's pan does nothing */
    {
    AspPlace mx = { 0, 0, 0, 1, 2, 1 }, mx2 = { 0, 0, 0, -1, -4, 1 };
    int sl, sr, ms[2];
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 0, 0, 1 }, 1, &sl, &sr );
    CHECK( sl == 0 && sr == 0 ); /* centre: both unshifted */
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 0, -3, 1 }, 1, &sl, &sr );
    CHECK( sl == -3 && sr == 3 ); /* left: balanced, l louder r quieter */
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 1, 2, 1 }, 1, &sl, &sr );
    CHECK( sl == 1 && sr == -3 );
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 0, 1, 1 }, 1, &sl, &sr );
    CHECK( sl == 1 && sr == -1 ); /* /1: l -1, r +1 */
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 0, -2, 1 }, 1, &sl, &sr );
    CHECK( sl == -2 && sr == 2 ); /* \\2: l +2, r -2 */
    asp_place_shifts( ( AspPlace ){ 0, 0, 0, 0, 5, 1 }, 0, &sl, &sr );
    CHECK( sl == 0 && sr == 0 ); /* stereo: pan does nothing */
      {
      int g, p;
      asp_place_to_mix( hl, 1, &g, &p );
      CHECK( g == -15 && p == -15 );
      asp_place_to_mix( c11, 1, &g, &p );
      CHECK( g == -1 && p == 0 );
      }
    CHECK( asp_move_take( t, s, b.id, -1, 0, -1, hr, mx ) == 0 );
    int32_t *bm = malloc( 30000 * 4 );
    for( int i = 0; i < 30000; i++ )
      bm[i] = S[2 * i]; /* a is, since the conversion, its left channel as mono */
    memset( model, 0, sizeof model );
    mput( bm, 30000, 1, 0, 1, c11 );
    asp_place_shifts( mx, 1, &ms[0], &ms[1] );
    for( int i = 0; i < 9000; i++ )
      {
      int64_t at = ( 48000 + i ) % LOOP;
      model[2 * at] += asp_level( M[i], ms[0] );
      model[2 * at + 1] += asp_level( M[i], ms[1] );
      }
    CHECK( same( t ) );
    CHECK( asp_move_take( t, s, b.id, -1, 0, -1, mx, mx2 ) == 0 );
    CHECK( asp_move_take( t, s, b.id, -1, 0, -1, mx2, ASP_PLACE_OFF ) == 0 );
    memset( model, 0, sizeof model );
    mput( bm, 30000, 1, 0, 1, c11 );
    CHECK( same( t ) );
    CHECK( asp_move_take( t, s, b.id, -1, 0, -1, ASP_PLACE_OFF, hr ) == 0 );
    free( bm );
    }

    /* a part of a take out again, and back */
    {
    AspPlace st = { 0, 0, 0 };
    CHECK( asp_tank_clear( t ) == 0 );
    memset( model, 0, sizeof model );
    CHECK( same( t ) );
    CHECK( asp_move_take( t, s, a.id, -1, 0, -1, OFF, st ) == 0 );
    mput( S, 30000, 2, 0, 1, st );
    CHECK( same( t ) );
    CHECK( asp_move_take( t, s, a.id, -1, 100, 5000, st, OFF ) == 0 ); /* frames 100 .. 5000 only */
    mput( S + 200, 4900, 2, 100, -1, st );
    CHECK( same( t ) );
    CHECK( asp_move_take( t, s, a.id, -1, 100, 5000, OFF, st ) == 0 );
    mput( S + 200, 4900, 2, 100, 1, st );
    CHECK( same( t ) );
    asp_move_take( t, s, a.id, -1, 0, -1, st, OFF );
    memset( model, 0, sizeof model );
    CHECK( same( t ) );
    }

    /* several jobs in one walk: they begin on different chips, one is longer than the loop, one wraps past its end, and
       one has nothing to do. no jobs at all still stamps the chips */
    {
    AspPlace st = { 0, 0, 0 }, c = { 1, 1, 0 };
    AspJob *js[4] = { asp_job_take( s, b.id, 0, -1, OFF, -1, c, -1 ), asp_job_take( s, a.id, 0, -1, OFF, -1, st, -1 ),
                      asp_job_take( s, a.id, 15000, 25000, OFF, -1, sw, -1 ),
                      asp_job_take( s, a.id, 30000, -1, OFF, -1, st, -1 ) };
    CHECK( asp_job_first_chip( js[0], LOOP ) == 0 && asp_job_first_chip( js[2], LOOP ) == 1 );
    CHECK( asp_jobs_run( t, js, 4, 42 ) == 0 );
    mput( M, 9000, 1, 48000, 1, c );
    mput( S, 30000, 2, 0, 1, st );
    mput( S + 2 * 15000, 10000, 2, 15000, 1, sw );
    CHECK( same( t ) && stamped( t, 42 ) );
    for( int i = 0; i < 4; i++ )
      asp_job_free( js[i] );

    CHECK( asp_jobs_run( t, NULL, 0, 43 ) == 0 && same( t ) && stamped( t, 43 ) );
    asp_tank_clear( t );
    memset( model, 0, sizeof model );
    }

    /* the chip path: the loop is 3 chips (9600, 9600, 811); the takes lie at positions that are not chip aligned, and
       one is longer than the loop */
    {
    AspPlace st = { 0, 0, 0 }, c = { 1, 1, 0 };
    const int fwd[3] = { 0, 1, 2 }, now2[3] = { 2, 0, 1 };
    int64_t cost = 0;
    asp_tank_clear( t );
    memset( model, 0, sizeof model );
    memset( cm, 0, sizeof cm );
    /* 30000 frames at 0: two laps on chips 0 and 1, one on chip 2 */
    AspJob *j = asp_job_take( s, a.id, 0, -1, OFF, -1, st, -1 );
    CHECK( asp_job_cells_left( j, LOOP ) == 5 && asp_job_first_chip( j, LOOP ) == 0 );
    CHECK( asp_job_wants( j, LOOP, 2 ) );
    CHECK( visits( j, fwd, 3, &cost ) == 5 && cost > 0 ); /* the 5 cells took 5 visits, in head order */
    CHECK( asp_job_cells_left( j, LOOP ) == 0 && ! asp_job_wants( j, LOOP, 0 ) );
    asp_job_free( j );
    mput( S, 30000, 2, 0, 1, st );
    CHECK( csame() );

    memset( model, 0, sizeof model );
    memset( cm, 0, sizeof cm );
    /* mono, 9000 frames at 48000 (= 7978 in the loop): chips 0 (end) and 1 */
    j = asp_job_take( s, b.id, 0, -1, OFF, -1, c, -1 );
    CHECK( asp_job_cells_left( j, LOOP ) == 2 && asp_job_first_chip( j, LOOP ) == 0 && ! asp_job_wants( j, LOOP, 2 ) );
    CHECK( visits( j, now2, 3, NULL ) == 3 ); /* NOW from chip 2: 2 has nothing, then 0, then 1 */
    asp_job_free( j );
    mput( M, 9000, 1, 48000, 1, c );
    CHECK( csame() );

    /* killed after its first visit: a new job, told that visit was made, finishes the rest and the sum is whole */
    memset( model, 0, sizeof model );
    memset( cm, 0, sizeof cm );
    j = asp_job_take( s, b.id, 0, -1, OFF, -1, c, -1 );
    CHECK( visits( j, fwd, 3, NULL ) > 0 );
    asp_job_free( j );
    mput( M, 9000, 1, 48000, 1, c );
    CHECK( csame() );
    j = asp_job_take( s, b.id, 0, -1, c, -1, OFF, -1 ); /* take it out again: chip 0 first, then the job dies */
    CHECK( asp_job_chip( j, LOOP, 0, cm[0], NULL ) == 0 );
    asp_job_free( j );
    j = asp_job_take( s, b.id, 0, -1, c, -1, OFF, -1 );
    CHECK( asp_job_replay( j, LOOP, 0, 1 ) == 0 && asp_job_cells_left( j, LOOP ) == 1 );
      {
      int o1[1] = { 1 };
      CHECK( visits( j, o1, 1, NULL ) == 1 );
      }
    asp_job_free( j );
    memset( model, 0, sizeof model );
    CHECK( csame() );

    /* a part of a take, and a take out again: frames 100 .. 5000 of a, in and out */
    memset( model, 0, sizeof model );
    memset( cm, 0, sizeof cm );
    j = asp_job_take( s, a.id, 100, 5000, OFF, -1, st, -1 );
    CHECK( visits( j, fwd, 3, NULL ) > 0 );
    asp_job_free( j );
    mput( S + 200, 4900, 2, 100, 1, st );
    CHECK( csame() );
    j = asp_job_take( s, a.id, 100, 5000, st, -1, OFF, -1 );
    CHECK( visits( j, now2, 3, NULL ) > 0 );
    asp_job_free( j );
    memset( model, 0, sizeof model );
    CHECK( csame() );
    }

    /* three minutes through the chip path, 400 laps, exact */
    {
    AspPlace st = { 0, 0, 0 };
    const int fwd[3] = { 0, 1, 2 };
    const int64_t N = 48000LL * 180;
    char big[300];
    snprintf( big, sizeof big, "%s/big2.d32", dir );
    FILE *f = fopen( big, "wb" );
    for( int64_t i = 0; i < N; i += 4096 )
      {
      unsigned char bb[4096 * 8];
      int64_t k = N - i < 4096 ? N - i : 4096;
      for( int64_t m = 0; m < k * 2; m++ )
        {
        uint32_t v = (uint32_t)hv( i * 2 + m );
        bb[4 * m] = v;
        bb[4 * m + 1] = v >> 8;
        bb[4 * m + 2] = v >> 16;
        bb[4 * m + 3] = v >> 24;
        }
      fwrite( bb, 8, k, f );
      }
    fclose( f );
    AspTake bg;
    CHECK( asp_take_add_d32( s, 5, 0, big, 2, 48000, "off", 0, &bg ) == 0 );
    unlink( big );
    memset( model, 0, sizeof model );
    memset( cm, 0, sizeof cm );
    AspJob *j = asp_job_take( s, bg.id, 0, -1, OFF, -1, st, -1 );
    int64_t cost = 0;
    CHECK( visits( j, fwd, 3, &cost ) > 0 );
    asp_job_free( j );
    for( int64_t i = 0; i < N; i++ )
      {
      int64_t at = i % LOOP;
      model[2 * at] += hv( i * 2 );
      model[2 * at + 1] += hv( i * 2 + 1 );
      }
    CHECK( csame() );
    CHECK( cost < 3 * N ); /* the stacked offsets were used: not a decode from the top for every lap */
    }

    /* what cannot be moved says so: a channel that is not there, a take that never ended, one cut short, one damaged */
    {
    AspPlace st = { 0, 0, 0 };
    char part[300], tp[300];
    AspTake c;
    unsigned char art[ASP_ARTIST];
    asp_artist_local( art, 1 );
    CHECK( asp_job_take( s, a.id, 0, -1, OFF, 2, st, -1 ) == NULL );
    snprintf( part, sizeof part, "%s/unfinished.part", dir );
    AspTakeW *w = asp_tw_open( part, art, 2, 48000, 0 );
    asp_tw_put( w, S, 9600 );
    asp_tw_abort( w );
    CHECK( asp_job_open( part, 0, 0, -1, OFF, -1, st, -1 ) == NULL );
    int32_t *C = mk( 30000, 2, 9 );
    wr( f1, C, 30000, 2 );

    CHECK( asp_take_add_d32( s, 3, 0, f1, 2, 48000, "off", 0, &c ) == 0 && asp_take_path( s, &c, tp, sizeof tp ) == 0 );
      {
      char sz[300];
      snprintf( sz, sizeof sz, "%s.cut", tp );
      snprintf( cmd, sizeof cmd, "cp %s %s && truncate -s 60000 %s", tp, sz, sz );
      if( system( cmd ) )
        {
        }
      AspJob *j = asp_job_open( sz, 0, 0, -1, OFF, -1, st, -1 );
      CHECK( j && asp_jobs_run( t, &j, 1, 0 ) == -1 );
      asp_job_free( j );
      }
      {
      char sz[300];
      snprintf( sz, sizeof sz, "%s.bad", tp );
      snprintf( cmd, sizeof cmd, "cp %s %s && printf 'XXXXXXXX' | dd of=%s bs=1 seek=40000 conv=notrunc 2>/dev/null",
                tp, sz, sz );
      if( system( cmd ) )
        {
        }
      AspJob *j = asp_job_open( sz, 0, 0, -1, OFF, -1, st, -1 );
      CHECK( j && asp_jobs_run( t, &j, 1, 0 ) == -1 );
      asp_job_free( j );
      }
    free( C );
    asp_tank_clear( t );
    }

    /* a take of three minutes goes through without being held: the memory it took is a block, not the take */
    {
    AspPlace st = { 0, 0, 0 };
    const int64_t N = 48000LL * 180;
    char big[300];
    snprintf( big, sizeof big, "%s/big.d32", dir );
    FILE *f = fopen( big, "wb" );
    for( int64_t i = 0; i < N; i += 4096 )
      {
      unsigned char b[4096 * 8];
      int64_t k = N - i < 4096 ? N - i : 4096;
      for( int64_t m = 0; m < k * 2; m++ )
        {
        uint32_t v = (uint32_t)hv( i * 2 + m );
        b[4 * m] = v;
        b[4 * m + 1] = v >> 8;
        b[4 * m + 2] = v >> 16;
        b[4 * m + 3] = v >> 24;
        }
      fwrite( b, 8, k, f );
      }
    fclose( f );
    AspTake bg;
    CHECK( asp_take_add_d32( s, 4, 0, big, 2, 48000, "off", 0, &bg ) == 0 );
    unlink( big );
    struct rusage ru;
    getrusage( RUSAGE_SELF, &ru );
    long before = ru.ru_maxrss;
    asp_tank_clear( t );
    memset( model, 0, sizeof model );
    CHECK( asp_move_take( t, s, bg.id, -1, 0, -1, OFF, st ) == 0 );
    getrusage( RUSAGE_SELF, &ru );
#ifdef __SANITIZE_ADDRESS__
    (void)before; /* the address sanitizer holds on to what is freed, so this would measure that */
#else
    CHECK( ru.ru_maxrss - before < 16 * 1024 ); /* kb: the take is 66 MB decoded */
#endif
    for( int64_t i = 0; i < N; i++ )
      {
      int64_t at = i % LOOP;
      model[2 * at] += hv( i * 2 );
      model[2 * at + 1] += hv( i * 2 + 1 );
      }
    CHECK( same( t ) ); /* and it came out exact, nine thousand times over the loop */
    CHECK( asp_move_take( t, s, bg.id, -1, 0, -1, st, OFF ) == 0 );
    memset( model, 0, sizeof model );
    CHECK( same( t ) ); /* and out again, to nothing */
    }

  /* rebuild from state: flip and mono follow the log */
  asp_take_set_state( s, a.id, "{\"status\":\"mix\",\"lev\":[\"2\",\"1\"],\"flip\":1,\"gone\":0}", "t", 1 );
  asp_take_set_state( s, b.id, "{\"status\":\"mix\",\"lev\":[\"1\",\"1\"],\"mono\":1}", "t", 2 );
  memset( model, 0, sizeof model );
  mput( S, 30000, 2, 0, 1, sw );
  mput( M, 9000, 1, 48000, 1, c11 );
  CHECK( asp_rebuild( t, s, -1 ) == 0 && same( t ) );
  CHECK( stamped( t, (uint64_t)asp_log_last( s ) ) );
  int64_t pk;
  CHECK( asp_take_peak( s, b.id, -1, &pk ) == 0 && pk > 0 );
  AspTakeState ps;
  asp_parse_state( "{\"status\":\"mix\",\"lev\":[\"1\",\"-\"],\"flip\":1,\"peak\":777,\"len\":55}", &ps );
  CHECK( ps.l == 1 && ps.r == ASP_LEV_OFF && ps.flip == 1 && ps.peak == 777 && ps.len == 55 );

    { /* read ahead: a take that wraps, one longer than the loop, and one whose file is cut short */
    char tp[1200], cut[1200];
    CHECK( asp_take_path( s, &a, tp, sizeof tp ) == 0 );
    CHECK( ahead_same( tp, LOOP ) == 1 );
    CHECK( ahead_same( tp, 23456 ) == 1 );
    snprintf( cut, sizeof cut, "%s/cut.a5t", dir );
    snprintf( cmd, sizeof cmd, "head -c 60000 %.300s > %.300s", tp, cut );
    CHECK( system( cmd ) == 0 );
    CHECK( ahead_same( cut, LOOP ) == -1 );
    }

  asp_tank_close( t );
  asp_close( s );
  free( S );
  free( M );
  snprintf( cmd, sizeof cmd, "rm -rf %s", dir );

  if( system( cmd ) )
    {
    }
  printf( fails ? "%d FAILED\n" : "all job tests passed\n", fails );
  return fails != 0;
  }
