#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aspengine.h"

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

#define LOOP 25000
static int64_t model[LOOP * 2];

/* a sample at a level, done the plain way (99 is off) */
static int64_t lv( int64_t x, int lev )
  {
  return lev == 99 ? 0 : lev >= 0 ? x >> lev : x * ( 1 << -lev );
  }

/* n frames of repeatable stereo noise, also written to a raw file */
static int32_t *make( int frames, unsigned seed, const char *path )
  {
  int32_t *p = malloc( 8 * frames );
  unsigned x = seed;
  for( int i = 0; i < frames * 2; i++ )
    {
    x = x * 1664525u + 1013904223u;
    p[i] = (int32_t)( x ^ ( x << 9 ) );
    }

  FILE *f = fopen( path, "wb" );
  for( int i = 0; i < frames * 2; i++ )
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

  return p;
  }

/* the model: the same arithmetic done the slow plain way */
static void mput( const int32_t *p, int frames, int64_t start, int lo, int hi, int ol, int orr, int nl, int nr )
  {
  for( int i = lo; i < ( hi < 0 ? frames : hi ); i++ )
    {
    int64_t at = ( start + i ) % LOOP;
    model[2 * at] += lv( p[2 * i], nl ) - lv( p[2 * i], ol );
    model[2 * at + 1] += lv( p[2 * i + 1], nr ) - lv( p[2 * i + 1], orr );
    }
  }

/* is the whole tank what the model says */
static int same( AspTank *t )
  {
  static int64_t got[LOOP * 2];
  if( asp_tank_get( t, 0, LOOP, got ) )
    return 0;
  return ! memcmp( got, model, sizeof model );
  }

/* move a stretch of a take from one pair of levels to another */
static int apply( AspTank *t, AspStore *s, int64_t id, int64_t lo, int64_t hi, int ol, int orr, int nl, int nr )
  {
  AspPlace from = { ol, orr, 0, 0, 0, 0 }, to = { nl, nr, 0, 0, 0, 0 };
  return asp_move_take( t, s, id, -1, lo, hi, from, to );
  }

/* the tank: takes in and out, rebuild from the log, the header and the chips */
int main( void )
  {
  char dir[] = "/tmp/asptank_testXXXXXX", p[300], e[ASP_ERR], cmd[600];
  if( ! mkdtemp( dir ) )
    return 1;

    {
    char x[300];
    snprintf( x, sizeof x, "%s/cfg", dir );
    setenv( "XDG_CONFIG_HOME", x, 1 );
    }

  snprintf( p, sizeof p, "%s/s", dir );
  AspStore *s = asp_create( p, "{\"name\":\"t\"}", e );
  snprintf( p, sizeof p, "%s/loop.d64", dir );
  AspTank *t = asp_tank_create( p, LOOP, 48000, e, sizeof e );
  CHECK( s && t && asp_tank_frames( t ) == LOOP );

  CHECK( asp_level( -3, 1 ) == -2 && asp_level( 5, -2 ) == 20 && asp_level( 7, ASP_LEV_OFF ) == 0 );

  char fa[300], fb[300];
  snprintf( fa, sizeof fa, "%s/a.d32", dir );
  snprintf( fb, sizeof fb, "%s/b.d32", dir );
  int32_t *A = make( 30000, 11, fa ), *B = make( 7000, 22, fb ); /* A is longer than the loop */
  AspTake ta, tb;
  CHECK( asp_take_add_d32( s, 5, 0, fa, 2, 48000, "off", 0, &ta ) == 0 );
  CHECK( asp_take_add_d32( s, 5, 1, fb, 2, 48000, "off", 0, &tb ) == 0 ); /* 1 s in = 23000 into a 25000 loop */

  const int OFF = ASP_LEV_OFF;
  CHECK( apply( t, s, ta.id, 0, -1, OFF, OFF, 0, 0 ) == 0 );
  mput( A, 30000, 0, 0, -1, OFF, OFF, 0, 0 );
  CHECK( same( t ) );
  CHECK( apply( t, s, tb.id, 0, -1, OFF, OFF, 2, OFF ) == 0 );
  mput( B, 7000, 48000, 0, -1, OFF, OFF, 2, OFF );
  CHECK( same( t ) ); /* wraps past the loop end */
  CHECK( apply( t, s, ta.id, 0, -1, 0, 0, 1, -1 ) == 0 );
  mput( A, 30000, 0, 0, -1, 0, 0, 1, -1 );
  CHECK( same( t ) ); /* change of level */
  CHECK( apply( t, s, tb.id, 100, 5000, 2, OFF, OFF, OFF ) == 0 );
  mput( B, 7000, 48000, 100, 5000, 2, OFF, OFF, OFF );
  CHECK( same( t ) ); /* ranged removal */
  CHECK( apply( t, s, tb.id, 0, 100, 2, OFF, OFF, OFF ) == 0 );
  mput( B, 7000, 48000, 0, 100, 2, OFF, OFF, OFF );
  CHECK( apply( t, s, tb.id, 5000, -1, 2, OFF, OFF, OFF ) == 0 );
  mput( B, 7000, 48000, 5000, -1, 2, OFF, OFF, OFF );
  CHECK( same( t ) );
  CHECK( apply( t, s, ta.id, 0, -1, 1, -1, OFF, OFF ) == 0 );
  mput( A, 30000, 0, 0, -1, 1, -1, OFF, OFF );
    {
    static int64_t z[LOOP * 2];
    CHECK( ! memcmp( model, z, sizeof model ) && same( t ) );
    } /* exactly empty */

  /* states in the log, rebuild, and rebuild at an earlier log point */
  int64_t q0 = asp_log_last( s );
  asp_take_set_state( s, ta.id, "{\"status\":\"mix\",\"lev\":[\"1\",\"1\"],\"gone\":0}", "t", 1 );
  int64_t q1 = asp_take_set_state( s, tb.id, "{\"status\":\"mix\",\"lev\":[\"0\",\"-\"],\"gone\":1000}", "t", 2 );
  memset( model, 0, sizeof model );
  mput( A, 30000, 0, 0, -1, OFF, OFF, 1, 1 );
  mput( B, 7000, 48000, 1000, -1, OFF, OFF, 0, OFF );
  CHECK( asp_rebuild( t, s, -1 ) == 0 && same( t ) );
  memset( model, 0, sizeof model );
  mput( A, 30000, 0, 0, -1, OFF, OFF, 1, 1 );
  AspTakeState st;
  asp_parse_state( "{\"status\":\"mix\",\"lev\":[null,2]}", &st );
  CHECK( st.l == OFF && st.r == 2 );
  asp_take_set_state( s, tb.id, "{\"status\":\"off\"}", "t", 3 );
  CHECK( asp_rebuild( t, s, -1 ) == 0 && same( t ) );
  int64_t r = asp_revert( s, q1, "t" ); /* back to B in */
  memset( model, 0, sizeof model );
  mput( A, 30000, 0, 0, -1, OFF, OFF, 1, 1 );
  mput( B, 7000, 48000, 1000, -1, OFF, OFF, 0, OFF );
  CHECK( r > 0 && asp_rebuild( t, s, -1 ) == 0 && same( t ) );
  memset( model, 0, sizeof model );
  CHECK( asp_rebuild( t, s, q0 ) == 0 && same( t ) ); /* before any state: empty */

  CHECK( asp_tank_bind( t, asp_session_id( s ) ) == 0 );
  for( uint32_t k = 0; k < asp_tank_chips( t ); k++ )
    {
    static int64_t m[2 * ASP_TICK];
    AspChipHead h;
    CHECK( asp_tank_chip_read( t, k, &h, m ) == 0 );
    h.f.iter = 193;
    h.f.peak = 12345;
    h.f.seq = 77;
    CHECK( asp_tank_chip_write( t, k, &h, m ) == 0 );
    }
  asp_tank_close( t );
  t = asp_tank_open( p, e, sizeof e );
  CHECK( t && asp_tank_iter( t ) == 193 && asp_tank_peak( t ) == 12345 && asp_tank_frames( t ) == LOOP );
  CHECK( t && asp_tank_seq( t ) == 77 && asp_tank_rate( t ) == 48000 );
  CHECK( t && asp_tank_bound( t, asp_session_id( s ) ) &&
         ! asp_tank_bound( t, "0000000000000000000000000000000000000000000000000000000000000001" ) );
  CHECK( t && same( t ) ); /* the data is untouched by header writes */
    { /* the stream: a chip written whole reads back whole, with its own header and crc */
    AspChipHead h, g;
    uint32_t last = asp_tank_chips( t ) - 1;
    int nf = asp_tank_chip_frames( t, last );
    static int64_t m[2 * ASP_TICK], r[2 * ASP_TICK];
    CHECK( asp_tank_chips( t ) >= 1 && nf > 0 && nf <= ASP_TICK );
    for( int i = 0; i < 2 * nf; i++ )
      m[i] = (int64_t)i * 1000003 - 77;
    memset( &h, 0, sizeof h );
    h.f.iter = 5;
    h.f.pass = 9;
    h.f.seq = 3;
    h.f.peak = 4;
    h.f.out_shift = 2;
    CHECK( asp_tank_chip_write( t, last, &h, m ) == 0 );
    CHECK( asp_tank_chip_read( t, last, &g, r ) == 0 && ! memcmp( m, r, sizeof( int64_t ) * 2 * nf ) );
    CHECK( g.f.iter == 5 && g.f.pass == 9 && g.f.out_shift == 2 && g.f.index == last && g.f.frames == (uint32_t)nf &&
           g.f.rate == 48000 );
    int64_t back[2];
    CHECK( asp_tank_get( t, asp_tank_frames( t ) - 1, 1, back ) == 0 && back[0] == m[2 * nf - 2] );
    CHECK( asp_tank_chip_read( t, asp_tank_chips( t ), &g, m ) == -1 );
      {
      FILE *o = fopen( "/nonexistent/x", "rb" );
      CHECK( ! o );
      }
    }

    /* a flag this version does not know (older tools marked chips whose crc was not kept up): refused, never played */
    {
    static int64_t m[2 * ASP_TICK];
    AspChipHead h;
    CHECK( asp_tank_chip_read( t, 0, &h, m ) == 0 );
    h.f.flags = 2;
    CHECK( asp_tank_chip_write( t, 0, &h, m ) == 0 );
    asp_tank_close( t );
    t = asp_tank_open( p, e, sizeof e );
    CHECK( ! t && strstr( e, "flags" ) );
    }

  asp_close( s );
  free( A );
  free( B );
  snprintf( cmd, sizeof cmd, "rm -rf %s", dir );
  if( system( cmd ) )
    {
    }
  printf( fails ? "%d FAILED\n" : "all tank tests passed\n", fails );
  return fails != 0;
  }
