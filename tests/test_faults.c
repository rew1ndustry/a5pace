/* test_faults: ways a run can die, run short or be told to quit that once left the loop wrong or never ended.
   each scene ends by comparing the loop with one made new from the store: they must be the same to the sample. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include "aspcore.h"
#include "aspengine.h"
#include "simedge.h"
#include "sqlite3.h"
#include "takefile.h"

#define LOOP 300017
#define LAT 7001
#define TAKES 40

#define CHECK( x )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( x ) )                                                                                                      \
      {                                                                                                                \
      fprintf( stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #x );                                                    \
      fails++;                                                                                                         \
      }                                                                                                                \
    } while( 0 )

typedef struct
  {
  AspStore *s;
  AspTank *t;
  AspCore *c;
  Sim sim;
  char dir[64];
  char tank[300];
  } Rig;

static int fails;

/* the first column of the first row of a query on the rig's database, as text ("" if there is none) */
static void ask( const Rig *r, const char *sql, char *out, size_t n )
  {
  char p[400];
  sqlite3 *db;
  sqlite3_stmt *q = NULL;

  out[0] = 0;
  snprintf( p, sizeof p, "%s/s/session.db", r->dir );
  sqlite3_open_v2( p, &db, SQLITE_OPEN_READONLY, NULL );
  if( ! sqlite3_prepare_v2( db, sql, -1, &q, NULL ) && sqlite3_step( q ) == SQLITE_ROW && sqlite3_column_text( q, 0 ) )
    snprintf( out, n, "%s", (const char *)sqlite3_column_text( q, 0 ) );
  sqlite3_finalize( q );
  sqlite3_close( db );
  }

/* a core on the rig's tank, with a simulated card that has not synced yet */
static void core_start( Rig *r, const AspCoreCfg *cfg )
  {
  char e[ASP_ERR];

  r->t = asp_tank_open( r->tank, e, sizeof e );
  r->c = asp_core_open( r->s, r->t, cfg, e, sizeof e );
  free( r->sim.outs );
  sim_init( &r->sim, r->c, LAT, 40 );
  }

/* a new space in a folder of its own */
static void rig_open( Rig *r, const AspCoreCfg *cfg )
  {
  char p[300], e[ASP_ERR];

  memset( r, 0, sizeof *r );
  strcpy( r->dir, "/tmp/aspfault_testXXXXXX" );
  if( ! mkdtemp( r->dir ) )
    exit( 1 );
  snprintf( p, sizeof p, "%s/cfg", r->dir );
  setenv( "XDG_CONFIG_HOME", p, 1 );
  snprintf( p, sizeof p, "%s/s", r->dir );
  r->s = asp_create( p, "{\"name\":\"faults\",\"loop\":300017}", e );
  snprintf( r->tank, sizeof r->tank, "%s/loop.d64", r->dir );
  r->t = asp_tank_create( r->tank, LOOP, 48000, e, sizeof e );
  asp_tank_bind( r->t, asp_session_id( r->s ) );
  asp_tank_close( r->t );
  core_start( r, cfg );
  }

/* close the space and remove its folder */
static void rig_close( Rig *r )
  {
  char cmd[200];

  asp_core_close( r->c );
  asp_tank_close( r->t );
  asp_close( r->s );
  free( r->sim.outs );
  snprintf( cmd, sizeof cmd, "rm -rf %s", r->dir );
  if( system( cmd ) )
    fails++;
  }

/* tick until no move is left; 0 if that took longer than max ticks */
static int settle( Rig *r, int max )
  {
  while( asp_core_moves( r->c ) && max-- > 0 )
    sim_step( &r->sim );
  return asp_core_moves( r->c ) == 0;
  }

/* how many samples of the loop differ from one made new from the store */
static int64_t differ( Rig *r )
  {
  static int64_t live[2 * LOOP], made[2 * LOOP];
  char p[300], e[ASP_ERR];
  int64_t n = 0;

  snprintf( p, sizeof p, "%s/made.d64", r->dir );
  asp_core_flush( r->c );
  AspTank *b = asp_tank_create( p, LOOP, 48000, e, sizeof e );
  CHECK( asp_rebuild( b, r->s, -1 ) == 0 );
  asp_tank_get( r->t, 0, LOOP, live );
  asp_tank_get( b, 0, LOOP, made );
  asp_tank_close( b );
  for( int64_t i = 0; i < 2 * LOOP; i++ )
    n += live[i] != made[i];
  return n;
  }

/* play a burst and wait for the take it makes to end */
static void record( Rig *r )
  {
  AspCoreStatus st;
  int open = 0;

  sim_burst( &r->sim, ( r->sim.tickn + 2 ) * ASP_TICK + 500, 2, 0.1 );
  for( int i = 0; i < 200; i++ )
    {
    sim_step( &r->sim );
    asp_core_status( r->c, &st );
    if( st.take_open )
      open = 1;
    if( open && ! st.take_open )
      return;
    }
  CHECK( ! "a take was recorded" );
  }

/* put n takes of so many ticks in the loop, all different */
static void import_long( Rig *r, int n, int ticks )
  {
  static int32_t pcm[2 * ASP_TICK];

  for( int i = 0; i < n; i++ )
    {
    char part[1200];
    int64_t iter = 0;

    asp_tmp_path( r->s, part, sizeof part );
    AspTakeW *w = asp_tw_open( part, asp_artist_id( r->s ), 2, 48000, 0 );
    for( int k = 0; k < 2 * ASP_TICK; k++ )
      pcm[k] = ( k * 7919 + i ) % 100000 * 1000;
    for( int k = 0; k < ticks; k++ )
      asp_tw_put( w, pcm, ASP_TICK );
    asp_tw_close( w, 0, NULL );
    CHECK( asp_core_gen_add( r->c, &iter, strrchr( part, '/' ) + 1, "file", "", 0, 0, 1 ) > 0 );
    }
  }

/* the same, of two ticks */
static void import( Rig *r, int n )
  {
  import_long( r, n, 2 );
  }

/* a new take's correction is listed before it begins. its gain is changed then, and the run is killed half way through:
   the resume must finish with the new gain */
static void changed_then_killed( void )
  {
  AspCoreCfg cfg;
  Rig r;
  char row[200] = "";

  asp_core_defaults( &cfg );
  cfg.automix.mode = ASP_AUTOMIX_SWAP;
  cfg.automix.each = 1;
  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  for( int i = 0; i < 130; i++ )
    sim_step( &r.sim );
  for( int i = 0; i < 4 && ! row[0]; i++ ) /* every other take is flipped, so needs a correction */
    {
    settle( &r, 400 );
    record( &r );
    ask( &r, "select take_id from moves where pos=-1", row, sizeof row );
    }
  CHECK( row[0] );

  AspTake k;
  AspMixCmd m = { .set_gain = 1, .gsh = -3 };
  CHECK( asp_take_get( r.s, atoll( row ), &k ) == 0 );
  CHECK( asp_core_mix( r.c, k.iter, k.off, &m ) == 1 );
  ask( &r, "select to_p from moves", row, sizeof row );
  CHECK( ! strcmp( row, "0 0 0 -3 0 1" ) ); /* the list says what the move will do now */
  for( int i = 0; i < 200 && strcmp( row, "2" ); i++ )
    {
    sim_step( &r.sim );
    ask( &r, "select pass from moves", row, sizeof row );
    }
  CHECK( ! strcmp( row, "2" ) );

  core_start( &r, &cfg ); /* the old core is dropped as a kill drops it: nothing is closed */
  sim_sync( &r.sim );
  asp_core_safe( r.c, 1 );
  CHECK( settle( &r, 400 ) );
  CHECK( differ( &r ) == 0 );
  rig_close( &r );
  }

/* takes are wiped while the system will open hardly any more files: every one must still come out, a little later */
static void short_of_files( void )
  {
  AspCoreCfg cfg;
  Rig r;
  struct rlimit was, few;

  asp_core_defaults( &cfg );
  cfg.live = 0;
  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  import( &r, TAKES );
  CHECK( settle( &r, 400 ) );
  CHECK( differ( &r ) == 0 );

  getrlimit( RLIMIT_NOFILE, &was );
  few = was;
  few.rlim_cur = 25;
  setrlimit( RLIMIT_NOFILE, &few );
  CHECK( asp_core_wipe( r.c, 1 ) == TAKES );
  CHECK( settle( &r, 800 ) );
  setrlimit( RLIMIT_NOFILE, &was );
  CHECK( differ( &r ) == 0 );

  AspCoreStatus st;
  asp_core_status( r.c, &st );
  CHECK( st.loop_takes == 0 );
  char left[40];
  ask( &r, "select count(*) from moves", left, sizeof left );
  CHECK( ! strcmp( left, "0" ) );
  rig_close( &r );
  }

/* a big wipe with few moves allowed at once: the rest wait their turn, and every take still comes out */
static void few_at_once( void )
  {
  AspCoreCfg cfg;
  Rig r;
  char row[40];
  int most = 0;

  asp_core_defaults( &cfg );
  cfg.live = 0;
  cfg.moves = 4;
  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  import( &r, TAKES );
  CHECK( settle( &r, 1000 ) );
  CHECK( differ( &r ) == 0 );

  CHECK( asp_core_wipe( r.c, 1 ) == TAKES );
  for( int i = 0; i < 1000 && asp_core_moves( r.c ); i++ )
    {
    sim_step( &r.sim );
    ask( &r, "select count(*) from moves", row, sizeof row ); /* a move is listed from its first chip to its last */
    if( atoi( row ) > most )
      most = atoi( row );
    }

  CHECK( most == 4 );
  CHECK( asp_core_moves( r.c ) == 0 );
  CHECK( differ( &r ) == 0 );

  AspCoreStatus st;
  asp_core_status( r.c, &st );
  CHECK( st.loop_takes == 0 );
  rig_close( &r );
  }

/* a take whose file is gone cannot be moved: the quit still ends, and the store still says what the loop holds */
static void file_gone( void )
  {
  AspCoreCfg cfg;
  Rig r;
  AspTake k;
  char p[1200], before[300], after[300];

  asp_core_defaults( &cfg );
  cfg.live = 0;
  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  import( &r, 1 );
  CHECK( settle( &r, 400 ) );
  ask( &r, "select args_json from log where type='take_state' order by seq desc limit 1", before, sizeof before );
  CHECK( asp_take_get( r.s, 1, &k ) == 0 );
  asp_take_path( r.s, &k, p, sizeof p );
  CHECK( unlink( p ) == 0 );
  CHECK( asp_core_wipe( r.c, 1 ) == 1 );
  asp_core_drain( r.c );
  CHECK( settle( &r, 100 ) );
  ask( &r, "select args_json from log where type='take_state' order by seq desc limit 1", after, sizeof after );
  CHECK( ! strcmp( before, after ) );
  rig_close( &r );
  }

/* quit while the round trip is still being hunted, and quit when a new hunt is asked for during the drain */
static void quit_in_the_hunt( void )
  {
  AspCoreCfg cfg;
  Rig r;
  int lap = LOOP / ASP_TICK + 1;

  asp_core_defaults( &cfg );
  cfg.live = 0;
  rig_open( &r, &cfg );
  import( &r, 3 );
  CHECK( asp_core_moves( r.c ) == 3 );
  asp_core_drain( r.c );
  CHECK( settle( &r, 2 * lap ) );
  CHECK( differ( &r ) == 0 );
  rig_close( &r );

  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  import( &r, 3 );
  asp_core_drain( r.c );
  sim_step( &r.sim );
  asp_core_resync( r.c );
  CHECK( settle( &r, 2 * lap ) );
  CHECK( differ( &r ) == 0 );
  rig_close( &r );
  }

/* a run is killed with a move half done and the loop is then made anew (a5rebuild, a5recover): the next run must not
   do the rest of it */
static void rebuilt_half_way( void )
  {
  AspCoreCfg cfg;
  Rig r;
  char row[200], e[ASP_ERR];

  asp_core_defaults( &cfg );
  cfg.live = 0;
  rig_open( &r, &cfg );
  sim_sync( &r.sim );
  import( &r, 2 );
  CHECK( settle( &r, 400 ) );
  asp_core_wipe( r.c, 1 );
  for( int i = 0; i < 200; i++ )
    {
    sim_step( &r.sim );
    ask( &r, "select count(*) from moves where pass>0", row, sizeof row );
    if( ! strcmp( row, "2" ) )
      break;
    }
  CHECK( ! strcmp( row, "2" ) );

  CHECK( asp_rebuild_file( r.s, r.tank, e, sizeof e ) == 0 );
  core_start( &r, &cfg );
  sim_sync( &r.sim );
  CHECK( asp_core_moves( r.c ) == 0 );
  CHECK( settle( &r, 400 ) );
  CHECK( differ( &r ) == 0 );
  AspCoreStatus st;
  asp_core_status( r.c, &st );
  CHECK( st.loop_takes == 0 );
  rig_close( &r );
  }

/* the run that will be killed: its rows are written by the scribe, which is made slow, so when the kill comes the store is
   behind the loop. it wipes takes longer than the loop, and dies `ticks` later; or, if resync is given, it loses the
   alignment then, and dies that much later still */
static void run_and_die( int tell, int ticks, int resync )
  {
  AspCoreCfg cfg;
  Rig r;
  char row[40] = "";

  setenv( "ASP_SCRIBE_PAUSE_MS", "150", 1 );
  asp_core_defaults( &cfg );
  cfg.live = 0;
  rig_open( &r, &cfg );
  asp_store_keeper( r.s );
  sim_sync( &r.sim );
  import_long( &r, 3, 45 );
  if( ! settle( &r, 400 ) )
    _exit( 1 );
  for( int i = 0; i < 500 && strcmp( row, "3" ); i++ ) /* until the takes have their rows */
    {
    usleep( 10000 );
    asp_store_poll( r.s );
    asp_store_wait( r.s, asp_store_mark( r.s ) );
    ask( &r, "select count(*) from takes", row, sizeof row );
    }

  asp_core_wipe( r.c, 1 );
  for( int i = 0; i < ticks; i++ )
    sim_step( &r.sim );
  if( resync )
    {
    asp_core_edge( r.c, 0, 100 );
    for( int i = 0; i < resync; i++ )
      sim_step( &r.sim );
    }

  if( write( tell, r.dir, sizeof r.dir ) != sizeof r.dir )
    _exit( 1 );
  raise( SIGKILL );
  }

/* a run is really killed, with rows still on their way to the store: the resume must see by the loop itself how far each
   move got. returns how many chips further that was than the store said */
static int killed_behind( int ticks, int resync )
  {
  AspCoreCfg cfg;
  Rig r;
  int p[2], rc;
  char path[300], e[ASP_ERR], said[40], found[40];

  if( pipe( p ) )
    return 0;
  fflush( stdout );
  pid_t pid = fork();
  if( ! pid )
    run_and_die( p[1], ticks, resync );
  close( p[1] );

  memset( &r, 0, sizeof r );
  rc = read( p[0], r.dir, sizeof r.dir ) == (ssize_t)sizeof r.dir;
  close( p[0] );
  waitpid( pid, NULL, 0 );
  CHECK( rc );
  if( ! rc )
    return 0;

  snprintf( path, sizeof path, "%s/s", r.dir );
  snprintf( r.tank, sizeof r.tank, "%s/loop.d64", r.dir );
  r.s = asp_open( path, 0, e );
  ask( &r, "select sum(pass) from moves", said, sizeof said );
  asp_core_defaults( &cfg );
  cfg.live = 0;
  core_start( &r, &cfg );
  ask( &r, "select sum(pass) from moves", found, sizeof found );
  CHECK( asp_core_moves( r.c ) == 3 );

  sim_sync( &r.sim );
  CHECK( settle( &r, 400 ) );
  CHECK( differ( &r ) == 0 );
  AspCoreStatus st;
  asp_core_status( r.c, &st );
  CHECK( st.loop_takes == 0 );
  rig_close( &r );
  return atoi( found ) - atoi( said );
  }

/* kills at several moments. in some of them the store must have been behind, or nothing was tried */
static void killed_while_writing( void )
  {
  int behind = 0;

  behind += killed_behind( 34, 0 );
  behind += killed_behind( 41, 0 );
  behind += killed_behind( 58, 0 );
  CHECK( behind > 0 );
  killed_behind( 45, 3 ); /* the window has gone to the loop, and the hunt is on */
  killed_behind( 45, 42 ); /* it plays again: chips are written that are not the moves' yet */
  killed_behind( 45, 45 ); /* and now they have gone on */
  }

/* the scenes, each on a space of its own */
int main( void )
  {
  changed_then_killed();
  short_of_files();
  few_at_once();
  file_gone();
  quit_in_the_hunt();
  rebuilt_half_way();
  killed_while_writing();
  if( fails )
    printf( "%d FAILED\n", fails );
  else
    printf( "all fault tests passed\n" );
  return fails != 0;
  }
