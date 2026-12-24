/* test_golden: a fixed performance, and checksums of all that came out of it. work on the loop's insides must not
   change them.
   recording, automix, gain and pan, a take muted and played again, and an undo, over a few passes. the loop and the
   output have a sum each, so a
   change to how the output is brought down to fit can be told from a change to the loop itself.
   it is played twice, the second time with a clock that makes every tick look seconds late, and with the rows of the store
   queued for a thread of their own: time may be reported, but must decide nothing, so the sums must be the same.
   if a change is meant to alter the sound, run it with --print and put the new sums here, saying why in the commit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "aspcore.h"
#include "aspengine.h"
#include "simedge.h"

#define LOOP 300017
#define LAT 7001
#define PASSES 14

#define TANK_SUM 0x0a45684baa4ea7e7ULL
#define OUT_SUM 0xf672664cd56652cdULL

/* the same store's loop made anew by asp_rebuild: the moves of a closed tank must not change it either */
#define REBUILT_SUM 0x0a45684baa4ea7e7ULL

/* what came out of one performance; left: moves not finished */
typedef struct
  {
  uint64_t tank, out, rebuilt;
  int takes, left;
  } Sums;

/* set: every reading of the monotonic clock is a second later than the one before */
static int late;

/* the clock the whole program reads, in place of the system's. the keeper's thread reads it too: an atomic count */
int clock_gettime( clockid_t id, struct timespec *t )
  {
  static long jumped;
  int rc = (int)syscall( SYS_clock_gettime, id, t );

  if( id == CLOCK_MONOTONIC && late )
    t->tv_sec += __atomic_add_fetch( &jumped, 1, __ATOMIC_RELAXED );
  return rc;
  }

/* fnv-1a over the values, low byte first whatever the machine */
static uint64_t sum64( uint64_t h, int64_t v )
  {
  for( int i = 0; i < 8; i++ )
    h = ( h ^ ( (uint64_t)v >> ( 8 * i ) & 0xff ) ) * 1099511628211ULL;
  return h;
  }

/* every output tick goes into the sum */
static void hear( void *u, const int32_t *in, const int32_t *out )
  {
  uint64_t *h = u;

  (void)in;
  for( int i = 0; i < 2 * ASP_TICK; i++ )
    *h = sum64( *h, out[i] );
  }

/* a mix change to the take with this id (they count from 1 in the order they were recorded) */
static void mix_take( AspCore *c, AspStore *s, int64_t id, const AspMixCmd *m )
  {
  AspTake k;

  if( ! asp_take_get( s, id, &k ) )
    asp_core_mix( c, k.iter, k.off, m );
  }

/* play the performance in a space of its own and add up what came out; queued: with a keeper and a scribe, as a5pace has.
   0 if it could be done */
static int perform( Sums *sums, int queued )
  {
  static int64_t mix[2 * LOOP];
  char dir[] = "/tmp/golden_testXXXXXX", p[300], e[ASP_ERR], cmd[400];
  uint64_t out = 14695981039346656037ULL, tank = out;
  AspCoreStatus st;
  AspCoreCfg cfg;
  Sim sim;

  if( ! mkdtemp( dir ) )
    return -1;
  snprintf( p, sizeof p, "%s/cfg", dir );
  setenv( "XDG_CONFIG_HOME", p, 1 );
  snprintf( p, sizeof p, "%s/s", dir );
  AspStore *s = asp_create( p, "{\"name\":\"golden\"}", e );
  if( queued )
    asp_store_keeper( s );
  snprintf( p, sizeof p, "%s/loop.d64", dir );
  AspTank *t = asp_tank_create( p, LOOP, 48000, e, sizeof e );
  asp_tank_bind( t, asp_session_id( s ) );

  asp_core_defaults( &cfg );
  cfg.declared_latency = LAT; /* no hunt: every tick is the same in every run */
  cfg.automix.mode = ASP_AUTOMIX_SWAP;
  cfg.automix.each = 1;

  AspCore *c = asp_core_open( s, t, &cfg, e, sizeof e );
  sim_init( &sim, c, LAT, 40 );
  sim.tap = hear;
  sim.tapu = &out;

  int lap = LOOP / ASP_TICK + 1;
  AspMixCmd louder = { .set_gain = 1, .gsh = 2 }, quieter = { .set_gain = 1, .gsh = -3 };
  AspMixCmd side = { .set_pan = 1, .pan = 2 }, mute = { .act = ASP_MIX_MUTE }, play = { .act = ASP_MIX_PLAY };
  for( int i = 0; i < PASSES * lap; i++ )
    {
    int pass = i / lap;
    if( i % lap == 8 && pass >= 2 &&
        pass <= 7 ) /* six takes, on one channel or both, some loud enough to need the gain down */
      sim_burst_hz( &sim, sim.tickn * ASP_TICK + 1000 + 777 * pass, pass % 3, pass & 1 ? 0.7 : 0.1, 220 + 110 * pass );
    if( i == 8 * lap )
      mix_take( c, s, 1, &louder );
    if( i == 8 * lap + 3 )
      mix_take( c, s, 2, &quieter );
    if( i == 9 * lap + 5 )
      mix_take( c, s, 3, &side );
    if( i == 9 * lap + 9 )
      mix_take( c, s, 4, &mute );
    if( i == 11 * lap + 2 )
      mix_take( c, s, 4, &play );
    if( i == 12 * lap )
      asp_core_undo( c, 0, 0 );
    sim_step( &sim );
    asp_store_poll( s );
    }

  asp_core_drain( c );
  for( int i = 0; i < 400 && asp_core_moves( c ); i++ )
    sim_step( &sim );
  asp_core_status( c, &st );
  int left = asp_core_moves( c );
  asp_core_flush( c );
  asp_tank_get( t, 0, LOOP, mix );

  for( int64_t i = 0; i < 2 * LOOP; i++ )
    tank = sum64( tank, mix[i] );
  int takes = st.loop_takes;

  asp_core_close( c );
  asp_tank_close( t );

  /* the loop once more, from the store alone */
  uint64_t rebuilt = 14695981039346656037ULL;
  snprintf( p, sizeof p, "%s/rebuilt.d64", dir );
  t = asp_tank_create( p, LOOP, 48000, e, sizeof e );
  if( ! t || asp_rebuild( t, s, -1 ) || asp_tank_get( t, 0, LOOP, mix ) )
    {
    printf( "FAIL the loop could not be rebuilt\n" );
    return -1;
    }

  for( int64_t i = 0; i < 2 * LOOP; i++ )
    rebuilt = sum64( rebuilt, mix[i] );
  asp_tank_close( t );
  asp_close( s );
  free( sim.outs );
  snprintf( cmd, sizeof cmd, "rm -rf %s", dir );
  if( system( cmd ) )
    return -1;

  *sums = ( Sums ){ tank, out, rebuilt, takes, left };
  return 0;
  }

/* play the performance on time and late, then check the sums of the loop and the output */
int main( int argc, char **argv )
  {
  Sums a, b;

  if( perform( &a, 0 ) )
    return 1;

  if( argc > 1 && ! strcmp( argv[1], "--print" ) )
    {
    printf( "tank 0x%016llx out 0x%016llx rebuilt 0x%016llx takes %d moves left %d\n", (unsigned long long)a.tank,
            (unsigned long long)a.out, (unsigned long long)a.rebuilt, a.takes, a.left );
    return 0;
    }

  late = 1;
  if( perform( &b, 1 ) )
    return 1;
  if( a.tank != b.tank || a.out != b.out || a.rebuilt != b.rebuilt || a.takes != b.takes || a.left != b.left )
    {
    printf( "FAIL late ticks changed what came out: loop %s, output %s, moves left %d and %d\n",
            a.tank == b.tank ? "same" : "differs", a.out == b.out ? "same" : "differs", a.left, b.left );
    return 1;
    }

#ifdef __x86_64__
  if( a.tank != TANK_SUM )
    printf( "FAIL the loop is not what it was: 0x%016llx\n", (unsigned long long)a.tank );
  if( a.out != OUT_SUM )
    printf( "FAIL the output is not what it was: 0x%016llx\n", (unsigned long long)a.out );
  if( a.rebuilt != REBUILT_SUM )
    printf( "FAIL the rebuilt loop is not what it was: 0x%016llx\n", (unsigned long long)a.rebuilt );
  if( a.tank != TANK_SUM || a.out != OUT_SUM || a.rebuilt != REBUILT_SUM || a.left )
    return 1;
  printf( "golden test passed\n" );
#else
  printf( "golden sums skipped: they are for x86-64 (the gate and the simulated player use floating point)\n" );
#endif
  return 0;
  }
