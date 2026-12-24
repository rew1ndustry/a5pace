#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <time.h>
#include "aspcore.h"
#include "aspengine.h"
#include "gate.h"
#include "asppeaks.h"
#include "takefile.h"
#include "settings.h"

#define RATE 48000
#define HANG 10 /* ticks of silence a take keeps after the last sound */

typedef struct
  {
  int64_t id, iter, off, len, peak;
  AspPlace now, base; /* where it is (decided); where it was put when recorded */
  int in, mono, src, overlaps, gen, mark;
  char gtail[96]; /* ,"generated":"click","style":"beats" as the store has it, kept through every state rewrite */
  int64_t ready_pass; /* the first pass it may be faded in */
  } LoopTake;

/* a move is done to the chips one at a time as the output reaches them (see the window below). started: its first
   chip has been visited (it is then listed in the store); k0: that chip; nk: the chip it visits next (it keeps to
   the output's order, so a resume can replay it); n visits made in memory, nw of them written to the tank (vfirst:
   the loop chip number, unrolled, of the first not yet written); fin: no visit left; bad: it failed; fc: the chip
   its take starts on. the take's file is only open (job) from the first visit to the last, and at most MV_OPEN
   files are open at once: a wipe of a big space waits its turn rather than run out of files. from, to, osrc, nsrc:
   the change itself, known before the file is opened. resumed: it had begun in a run that was killed, and goes on
   at chip nk whatever else is waiting. a file that will not open is tried again (retry: the first tick it may be;
   fails: how often in a row while draining with nothing else running) */
#define MV_OPEN 64
#define MV_RETRY 5
#define MV_FAILS 3

typedef struct
  {
  AspJob *job;
  AspPlace from, to;
  int osrc, nsrc;
  int64_t id, row;
  int now;
  char st[300];
  char *part; /* a take that was thrown away has no row: its file, still to be opened (else NULL) */
  int started, fin, bad, resumed, told, fails;
  int64_t retry;
  int64_t fc, k0, nk, n, nw, vfirst;
  } Move;

/* a chip in the window: the tank's chip a (a = lap * chips + k, counted from the tick the loop began) in memory */
typedef struct
  {
  AspChipHead h;
  int64_t a;
  int64_t mix[2 * ASP_TICK];
  } WChip;

struct AspCore
  {
  AspStore *store;
  AspTank *tank;
  AspCoreCfg cfg;
  AspGate *gate;
  AspSync *sync;
  int64_t size;

  int phase, live, gate_ready, gate_relearn;
  int64_t tick, origin, latency, hush, gone, born;
  uint64_t iter, peak;
  int newt;

  int sync_k;
  int32_t sync_out[2 * ASP_SYNC_FRAMES], sync_in[2 * ASP_SYNC_FRAMES];

  int32_t cur[2 * ASP_TICK], prev[2 * ASP_TICK];
  int have_prev;

  /* the take in progress */
  AspTakeW *enc;
  char part[1200];
  int64_t t_iter, t_sec, t_off, t_frames;
  int t_wrapped, t_damaged, shh;
  AspPk pk; /* the take in progress: its level a tick, as far as it has got */

  /* takes in the loop, which the automix works on */
  LoopTake *lt;
  int nlt, caplt;
  int64_t pass, outpos;
  int swap_flip;
  int64_t swap_iter, swap_n;
  int t_feed; /* the take in progress is being put into the loop as it comes */
  /* its input: the one channel it is recorded from (mono from the start), or -1; and the input setting then */
  int t_fix, t_in;
  char profile[64], settings[1100];
  int started;
  double m_in[2], m_out[2]; /* the meters: rms of the last tick in dB */
  /* the tick's start, the time after which no move begins, the load of the last tick and the worst this pass
     (percent of a tick) */
  double t_tick, budget_ms, load, load_max;
  int out_shift; /* how far the last output tick was brought down to fit */
  int mix_now; /* the change being made is to be heard at once, not at the take's next start */

  /* level moves, run in order, a slice a tick */
  Move *mv;
  int nmv, capmv;
  /* the window: chips from the one just behind the record head to the last the next output tick touches; one read
     at the front and one write at the back a tick. all jobs and the live feed edit the chips here, in memory */
  WChip *win;
  int wcap, win_on, win_err;
  /* chips in the loop; held: [wa0, wa1); next chip the record head has not entered; next chip the output has not
     reached, where the moves visit; this tick's record start (frames from the loop's start) */
  int64_t chips, wa0, wa1, w_enter, v_enter, w_P;
  int drain; /* closing: every move runs as if it were NOW, until none is left */
  };

static int win_fits( const AspCore *c, int64_t latency );

/* write one event to the store's log, printf style, stamped with the current tick */
static void logf_( AspCore *c, const char *type, const char *form, ... )
  {
  char buf[600];
  va_list ap;
  va_start( ap, form );
  vsnprintf( buf, sizeof buf, form, ap );
  va_end( ap );
  asp_log( c->store, "aspace", type, buf, c->tick );
  }

/* timing: a phase of a tick that takes over SLOW_MS is logged (slow_phase), to find what starves the card */
#define SLOW_MS 20

/* the monotonic clock in milliseconds */
static double now_ms( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_MONOTONIC, &t );
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
  }

/* log the phase just ended if it was slow, and start timing the next */
static void lap( AspCore *c, const char *what, double *t0 )
  {
  double t = now_ms();
  if( t - *t0 > SLOW_MS )
    logf_( c, "slow_phase", "{\"what\":\"%s\",\"ms\":%.0f,\"recpos\":%lld}", what, t - *t0,
           (long long)( ( ( c->tick - c->origin ) * ASP_TICK ) % c->size ) );
  *t0 = now_ms();
  }

/* a message from the gate goes to the log, escaped as a JSON string */
static void gate_say( void *u, const char *line )
  {
  AspCore *c = u;
  char esc[300];
  int j = 0;
  for( const char *p = line; *p && j < 280; p++ )
    {
    if( *p == '"' || *p == '\\' )
      esc[j++] = '\\';
    esc[j++] = *p;
    }
  esc[j] = 0;
  logf_( c, "gate", "{\"msg\":\"%s\"}", esc );
  }

/* --- the takes in the loop --- */

/* a level as the state json has it: "-" for off, else the shift count */
static void lev_str( int lev, char *b )
  {
  if( lev == ASP_LEV_OFF )
    strcpy( b, "-" );
  else
    sprintf( b, "%d", lev );
  }

/* the state of a take, as the store keeps it */
static void state_json( const LoopTake *t, const char *status, char *buf, size_t n )
  {
  char l[8], r[8];
  lev_str( t->now.l, l );
  lev_str( t->now.r, r );
  char mx[60] = "";
  if( t->now.mixed )
    snprintf( mx, sizeof mx, ",\"mixed\":1,\"gsh\":%d,\"pan\":%d", t->now.gsh, t->now.pan );
  snprintf( buf, n,
            "{\"status\":\"%s\",\"lev\":[\"%s\",\"%s\"],\"flip\":%d,\"mono\":%d,\"src\":%d,\"len\":%lld,\"gone\":0,"
            "\"peak\":%lld%s%s}",
            status, l, r, t->now.flip, t->mono, t->src, (long long)t->len, (long long)t->peak, mx, t->gtail );
  }

/* a new, zeroed entry at the end of the takes in the loop */
static LoopTake *lt_add( AspCore *c )
  {
  if( c->nlt == c->caplt )
    {
    c->caplt = c->caplt ? 2 * c->caplt : 32;
    c->lt = realloc( c->lt, c->caplt * sizeof *c->lt );
    }
  memset( c->lt + c->nlt, 0, sizeof *c->lt );
  return c->lt + c->nlt++;
  }

typedef struct
  {
  AspCore *c;
  } Load;

/* apply a settings text to the gate and the core; what it does not name is left as it is */
static void apply_text( AspCore *c, const char *text )
  {
  char v[100];
  if( ! asp_settings_get( text, "gate", v, sizeof v ) )
    asp_gate_set( c->gate, atof( v ), 0 );
  if( ! asp_settings_get( text, "ring", v, sizeof v ) )
    asp_gate_set( c->gate, 0, atof( v ) );
  if( ! asp_settings_get( text, "lowcut", v, sizeof v ) )
    asp_gate_set_lowcut( c->gate, atof( v ) );
  if( ! asp_settings_get( text, "strict", v, sizeof v ) )
    asp_gate_set_strict( c->gate, atoi( v ) );
  if( ! asp_settings_get( text, "mono", v, sizeof v ) )
    c->cfg.mono_detect = atoi( v );
  if( ! asp_settings_get( text, "input", v, sizeof v ) )
    {
    c->cfg.input = ! strcmp( v, "left" ) ? 1 : ! strcmp( v, "right" ) ? 2 : ! strcmp( v, "stereo" ) ? 3 : 0;
    asp_gate_set_channels( c->gate, c->cfg.input == 1 ? 1 : c->cfg.input == 2 ? 2 : 3 );
    }
  if( ! asp_settings_get( text, "minpeak", v, sizeof v ) )
    c->cfg.minpeak = atof( v );
  if( ! asp_settings_get( text, "automix", v, sizeof v ) )
    {
    AspCoreCfg t = c->cfg;
    asp_settings_cfg( &t, text );
    c->cfg.automix = t.automix;
    }
  }

/* one take of the store (or the settings, id 0) comes into memory */
static void load_cb( int64_t id, const char *json, void *u )
  {
  AspCore *c = ( (Load *)u )->c;
  AspTakeState st;
  AspTake k;
  if( id == 0 ) /* the settings live here (they are not a take) */
    {
    const char *s = strstr( json, "\"settings\":\"" ), *p = strstr( json, "\"profile\":\"" );
    if( p )
      {
      p += 11;
      size_t l = strcspn( p, "\"" );
      if( l > 63 )
        l = 63;
      memcpy( c->profile, p, l );
      c->profile[l] = 0;
      }
    if( s )
      {
      s += 12;
      size_t l = strcspn( s, "\"" );
      if( l > 1099 )
        l = 1099;
      memcpy( c->settings, s, l );
      c->settings[l] = 0;
      if( c->started )
        apply_text( c, c->settings );
      }
    return;
    }

  asp_parse_state( json, &st );
  if( asp_take_get( c->store, id, &k ) )
    return;

  LoopTake *t = NULL;
  for( int i = 0; i < c->nlt; i++ )
    if( c->lt[i].id == id )
      t = c->lt + i; /* a take met again (a resumed move brings its state): replaced in place */
  if( t )
    memset( t, 0, sizeof *t );
  else
    t = lt_add( c );

  t->id = id;
  t->iter = k.iter;
  t->off = k.off;
  t->len = st.len >= 0 ? st.len : k.frames;
  t->now = t->base = ( AspPlace ){ st.l, st.r, st.flip, st.gsh, st.pan, st.mixed };
  t->in = strcmp( st.status, "off" ) != 0;
  t->mono = st.mono;
  t->src = st.src;
  t->peak = st.peak;
  t->gen = strstr( json, "\"generated\"" ) != NULL;

  if( t->gen ) /* the marker has to survive the state being rewritten */
    {
    const char *g = strstr( json, "\"generated\":\"" ), *y = strstr( json, "\"style\":\"" );
    int gl = g ? (int)strcspn( g + 13, "\"" ) : 0, yl = y ? (int)strcspn( y + 9, "\"" ) : 0;
    if( gl > 12 )
      gl = 12;
    if( yl > 24 )
      yl = 24;
    snprintf( t->gtail, sizeof t->gtail, ",\"generated\":\"%.*s\"%s%.*s%s", gl, g ? g + 13 : "",
              yl ? ",\"style\":\"" : "", yl, y ? y + 9 : "", yl ? "\"" : "" );
    }

  if( t->in && t->peak < 0 && asp_take_peak( c->store, id, t->mono ? t->src : -1, &t->peak ) )
    t->peak = 0;
  }

/* the configuration a core has when the caller gives none */
void asp_core_defaults( AspCoreCfg *c )
  {
  memset( c, 0, sizeof *c );
  asp_sync_defaults( &c->sync );
  c->live = 1;
  c->feed = 1;
  c->mono_detect = 1;
  c->mono_lev = 0;
  }

/* the moves a run left in the store's list (a kill): each goes on as if it were NOW, from the last chip written. a
   take that has no state yet (a new one) takes the state the move brings, and one that has takes it too: the
   in-memory take is where the moves are going */
static Move *mv_add( AspCore *c, int64_t id, int64_t pos0, AspPlace from, int osrc, AspPlace to, int nsrc,
                     const char *st );

/* take up the moves that the store still lists */
static void resume_moves( AspCore *c )
  {
  AspMove *mv = NULL;
  int n = 0, max = 256;
  Load ld = { c };

  for( ;; max *= 2 ) /* however many there are */
    {
    AspMove *more = realloc( mv, max * sizeof *mv );
    if( ! more )
      {
      logf_( c, "error", "{\"what\":\"no memory for the moves to resume\"}" );
      break;
      }
    mv = more;
    n = asp_moves_list( c->store, mv, max );
    if( n < max )
      break;
    }

  for( int i = 0; i < n; i++ )
    {
    AspMove *k = mv + i;
    AspPlace f, g;
    AspTake t;
    memcpy( &f, k->from, sizeof f );
    memcpy( &g, k->to, sizeof g );
    if( k->state[0] )
      load_cb( k->take, k->state, &ld );
    int64_t pos0 = asp_take_get( c->store, k->take, &t ) ? 0 : t.off * t.rate;
    Move *m = mv_add( c, k->take, pos0, f, k->osrc, g, k->nsrc, k->state );
    m->row = k->id;
    m->now = 1;
    if( k->pos >= 0 ) /* it had begun: pos is the first chip it visited, pass how many chips of it were written */
      {
      m->resumed = 1;
      m->k0 = k->pos;
      m->n = m->nw = k->pass;
      m->nk = ( k->pos + k->pass ) % c->chips;
      }
    logf_( c, "move_resumed", "{\"take\":%lld,\"first_chip\":%lld,\"chips_done\":%lld}", (long long)k->take,
           (long long)k->pos, (long long)( k->pos >= 0 ? k->pass : 0 ) );
    }

  free( mv );
  }

/* a core for a store and its tank; NULL, with the reason in err, if they cannot be used */
AspCore *asp_core_open( AspStore *s, AspTank *t, const AspCoreCfg *cfg, char *err, int errn )
  {
  AspCoreCfg d;

  if( ! cfg )
    {
    asp_core_defaults( &d );
    cfg = &d;
    }
  if( ! asp_tank_bound( t, asp_session_id( s ) ) )
    {
    if( err )
      snprintf( err, errn, "the tank belongs to another session" );
    return NULL;
    }
  if( asp_tank_frames( t ) < 4 * ASP_TICK )
    {
    if( err )
      snprintf( err, errn, "the loop is too short" );
    return NULL;
    }
  if( cfg->declared_latency > 0 && asp_tank_frames( t ) < cfg->declared_latency + 4 * ASP_TICK )
    {
    if( err )
      snprintf( err, errn, "the loop is too short for the declared latency" );
    return NULL;
    }

  AspCore *c = calloc( 1, sizeof *c );
  c->store = s;
  c->tank = t;
  c->cfg = *cfg;
  c->size = asp_tank_frames( t );
  c->chips = asp_tank_chips( t );
  c->budget_ms = ( cfg->budget > 0 && cfg->budget <= 1 ? cfg->budget : 0.8 ) * ASP_TICK * 1000.0 / RATE;
  c->live = cfg->live;
  c->iter = asp_tank_iter( t );
  c->peak = asp_tank_peak( t );
  c->newt = 0;

  c->gate = asp_gate_new( gate_say, c );
  asp_gate_set( c->gate, cfg->gate_db, cfg->ring_db );
  if( cfg->lowcut > 0 )
    asp_gate_set_lowcut( c->gate, cfg->lowcut );
  asp_gate_set_channels( c->gate, cfg->input == 1 ? 1 : cfg->input == 2 ? 2 : 3 );
  asp_gate_set_strict( c->gate, cfg->strict );

  c->sync = asp_sync_new( &cfg->sync );
  c->phase = 0;

  Load ld = { c };
  asp_fold( s, -1, load_cb, &ld );
  resume_moves( c );
    { /* the count only goes up, and only a take moves it. a run starts in the next empty iteration: the one after
         the newest take's (not counting the generated 90000 series), 1 for a space with none. takes a killed run
         left without a row count too: their files are still there for a5recover, and must not be recorded over. the
         store says so, not the loop file's header (a cache: it is lost when the loop is rebuilt, and an old run
         could have left it wrong). during the run the count moves at the top of a pass, only if a take was in any
         tick of the iteration that ended (newt) */
    int64_t top = asp_top_left( s );
    for( int i = 0; i < c->nlt; i++ )
      if( c->lt[i].iter < 90000 && c->lt[i].iter > top )
        top = c->lt[i].iter;
    c->iter = (uint64_t)top + 1;
    c->newt = 0;
    }

  if( cfg->declared_latency > 0 ) /* declared, not measured: play from the first tick */
    {
    c->latency = cfg->declared_latency;
    c->origin = 0;
    c->hush = c->latency / ASP_TICK + 5;
    c->phase = 1;
    logf_( c, "sync_declared", "{\"frames\":%lld}", (long long)c->latency );
    }
  else
    logf_( c, "sync_start", "{\"level_shift\":%d}", asp_sync_level( c->sync ) );

  c->started = 1;
  logf_( c, "core_open", "{\"loop\":%lld,\"iter\":%llu,\"live\":%d,\"takes\":%d}", (long long)c->size,
         (unsigned long long)c->iter, c->live, c->nlt );
  return c;
  }

/* --- level moves and the window --- */

/* the chip model (nut, firm; see CLAUDE.md "Moves rule"). The tank is chips of one tick. The core keeps a window of
   them in memory: the front one read ahead, the back one under (or just behind) the record head, which is `latency`
   behind the playback head. Each tick reads one chip at the front and writes one at the back, on separate
   forward-only handles: no seeks but each handle's own wrap, no other tank access. Every job and the live feed of
   the open take edit the chips here. The live feed adds to the chip under the record head; a move adds to the chip
   the output is about to play (the front: read, update, gain, play), in any order among moves, so the sum is right
   in the end and an insert is heard within a tick. A normal move waits for the output to reach its take's first
   chip (it comes in at the next pass, nut: not mid-song), then is heard at once; NOW (!) begins on the chip being
   played. The record head stamps the iteration on the chips it enters. A chip is written once the record head is a
   tick past its end (a pre-roll can still reach back into it). A kill loses the edits in chips not yet written: the
   store's list of moves says how many chips each had written, and a resume redoes the rest. Frames are counted from
   the tick the loop began (rel * ASP_TICK); a chip is lap * chips + k, so a lap is a run of chips and the window
   never mistakes one lap for the next (the loop must be longer than the window). */

static int64_t fdiv_( int64_t a, int64_t b )
  {
  int64_t q = a / b;
  return a % b < 0 ? q - 1 : q;
  }

/* the remainder that goes with fdiv_: never negative */
static int64_t fmod_( int64_t a, int64_t b )
  {
  int64_t r = a % b;
  return r < 0 ? r + b : r;
  }

/* the frames in loop chip k (the last one of the loop may be short) */
static int chip_frames( const AspCore *c, int64_t k )
  {
  return k == c->chips - 1 ? (int)( c->size - k * ASP_TICK ) : ASP_TICK;
  }

/* the chip (lap * chips + k) that holds frame F */
static int64_t chip_of( const AspCore *c, int64_t F )
  {
  int64_t lap = fdiv_( F, c->size );
  return lap * c->chips + ( F - lap * c->size ) / ASP_TICK;
  }

/* the first frame of chip a */
static int64_t chip_start( const AspCore *c, int64_t a )
  {
  int64_t lap = fdiv_( a, c->chips );
  return lap * c->size + ( a - lap * c->chips ) * ASP_TICK;
  }

/* the frame just past chip a */
static int64_t chip_end( const AspCore *c, int64_t a )
  {
  return chip_start( c, a ) + chip_frames( c, fmod_( a, c->chips ) );
  }

/* the loop must be longer than the window, or a chip would be held twice */
static int win_fits( const AspCore *c, int64_t latency )
  {
  return c->size >= latency + 4 * ASP_TICK;
  }

/* chip a, if the window holds it, else NULL */
static WChip *win_get( AspCore *c, int64_t a )
  {
  if( ! c->win_on || a < c->wa0 || a >= c->wa1 )
    return NULL;
  WChip *w = c->win + fmod_( a, c->wcap );
  return w->a == a ? w : NULL;
  }

/* the frames at F (counted from the loop's start) in the window: the mix there and how many frames of that chip are
   left, or NULL */
static int64_t *win_at( AspCore *c, int64_t F, int64_t *room, WChip **wc )
  {
  int64_t a = chip_of( c, F );
  WChip *w = win_get( c, a );
  if( ! w )
    return NULL;
  int64_t off = F - chip_start( c, a );
  if( room )
    *room = chip_frames( c, fmod_( a, c->chips ) ) - off;
  if( wc )
    *wc = w;
  return w->mix + 2 * off;
  }

static void mv_row( AspCore *c, Move *m );
static void mv_gone( AspCore *c, Move *m );

/* move i leaves the list in memory (its row in the store is left as it is) */
static void mv_drop( AspCore *c, int i )
  {
  asp_job_free( c->mv[i].job );
  free( c->mv[i].part );
  memmove( c->mv + i, c->mv + i + 1, ( --c->nmv - i ) * sizeof *c->mv );
  }

/* move i is done */
static void mv_finish( AspCore *c, int i )
  {
  Move *m = c->mv + i;
  if( ! m->bad && m->id > 0 && m->st[0] )
    asp_take_set_state( c->store, m->id, m->st, "aspace", c->tick ); /* done: the take is now what the move made it */
  mv_gone( c, m );
  mv_drop( c, i );
  }

/* chip a has gone to the tank: the moves that visited it have it written */
static void win_wrote( AspCore *c, int64_t a )
  {
  for( int i = c->nmv - 1; i >= 0; i-- )
    {
    Move *m = c->mv + i;
    if( ! m->started || m->nw >= m->n || m->vfirst != a )
      continue;
    m->nw++;
    m->vfirst++;
    if( m->row )
      asp_move_progress( c->store, m->row, m->k0, m->nw );
    if( m->fin && m->nw == m->n )
      mv_finish( c, i );
    }
  }

/* read chip a from the tank into the window */
static void win_read( AspCore *c, int64_t a )
  {
  WChip *w = c->win + fmod_( a, c->wcap );
  int rc = asp_tank_chip_read( c->tank, (uint32_t)fmod_( a, c->chips ), &w->h, w->mix );
  if( rc ) /* a chip that will not read is silence (a5rebuild is for a corrupt loop) */
    {
    if( ! c->win_err )
      {
      c->win_err = 1;
      logf_( c, "error", "{\"what\":\"chip not read\",\"chip\":%lld,\"rc\":%d}", (long long)fmod_( a, c->chips ), rc );
      }
    memset( &w->h, 0, sizeof w->h );
    memset( w->mix, 0, sizeof w->mix );
    }
  w->a = a;
  }

/* write chip a of the window to the tank, its header brought up to date */
static void win_write( AspCore *c, int64_t a )
  {
  WChip *w = win_get( c, a );
  if( ! w )
    return;
  AspChipHead h = w->h;
  h.f.pass = (uint64_t)fdiv_( a, c->chips );
  h.f.seq = (uint64_t)asp_log_last( c->store );
  h.f.peak = c->peak;

  if( asp_tank_chip_write( c->tank, (uint32_t)fmod_( a, c->chips ), &h, w->mix ) )
    logf_( c, "error", "{\"what\":\"chip not written\",\"chip\":%lld}", (long long)fmod_( a, c->chips ) );
  win_wrote( c, a );
  }

/* the window is empty: it starts at the chip just behind the record head */
static void win_build( AspCore *c, int64_t P )
  {
  int cap = (int)( c->latency / ASP_TICK ) + 8;
  if( cap != c->wcap )
    {
    free( c->win );
    c->win = calloc( (size_t)cap, sizeof *c->win );
    c->wcap = cap;
    }

  for( int i = 0; i < c->wcap; i++ )
    c->win[i].a = INT64_MIN;

  c->wa0 = c->wa1 = chip_of( c, P - ASP_TICK );
  c->w_enter = chip_of( c, P );
  c->v_enter = chip_of( c, P + c->latency );
  c->win_on = 1;
  c->win_err = 0;
  }

/* at the start of a tick (record start P): the chips the record head has left go to the tank, and the front is read
   up to the last chip the next output tick touches */
static void win_advance( AspCore *c, int64_t P )
  {
  if( ! c->win_on )
    win_build( c, P );
  while( c->wa0 < c->wa1 && chip_end( c, c->wa0 ) <= P - ASP_TICK )
    {
    win_write( c, c->wa0 );
    c->wa0++;
    }
  int64_t af = chip_of( c, P + c->latency + ASP_TICK - 1 );
  while( c->wa1 <= af )
    win_read( c, c->wa1++ );
  c->w_P = P;
  }

/* resync, an edge drop or close: the whole window goes to the tank (the moves edit the front, ahead of the record
   head), and is empty */
static void win_flush( AspCore *c )
  {
  if( ! c->win_on )
    return;
  for( int64_t a = c->wa0; a < c->wa1; a++ )
    win_write( c, a ); /* the front chips too: the moves have edited them already */
  c->win_on = 0;
  }

/* the live feed of the open take: levels added at loop position p (counted on, it may pass the end of the loop) */
static void win_level( AspCore *c, int64_t p, const int32_t *pcm, int64_t n, int ol, int orr, int nl, int nr )
  {
  int64_t d = fmod_( p - c->w_P, c->size );
  if( d >= c->size - ASP_TICK )
    d -= c->size; /* at most a tick behind the record head (a pre-roll), or ahead */
  int64_t F = c->w_P + d;
  while( n > 0 )
    {
    int64_t room;
    int64_t *m = win_at( c, F, &room, NULL );
    if( ! m )
      {
      logf_( c, "error", "{\"what\":\"feed outside the window\",\"at\":%lld}", (long long)F );
      return;
      }
    int64_t k = n < room ? n : room;
    asp_mix_level( pcm, k, m, ol, orr, nl, nr );
    pcm += 2 * k;
    F += k;
    n -= k;
    }
  }

/* the next output tick (frames from P + latency) out of the window; silence where it is not held */
static void win_play( AspCore *c, int64_t P, int64_t *mix )
  {
  int64_t F = P + c->latency;
  memset( mix, 0, sizeof( int64_t ) * 2 * ASP_TICK );
  for( int64_t i = 0; i < ASP_TICK; )
    {
    int64_t room;
    int64_t *m = win_at( c, F + i, &room, NULL );
    if( ! m )
      break;
    int64_t k = ASP_TICK - i < room ? ASP_TICK - i : room;
    memcpy( mix + 2 * i, m, sizeof( int64_t ) * 2 * k );
    i += k;
    }
  }

/* the loop's range (max - min over both channels) on every chip the next output tick touches: the gain lookahead. A
   chip is looked at whole, so the slope may start up to one chip early (safe), and a clip never reaches the output
   unannounced */
static uint64_t win_look( AspCore *c, int64_t P )
  {
  int64_t F = P + c->latency, lo = 0, hi = 0, end = F + ASP_TICK;
  while( F < end )
    {
    int64_t a = chip_of( c, F );
    WChip *w = win_get( c, a );
    int64_t cs = chip_start( c, a ), n = chip_frames( c, fmod_( a, c->chips ) );
    if( w )
      for( int64_t i = 0; i < 2 * n; i++ )
        {
        int64_t v = w->mix[i];
        if( v < lo )
          lo = v;
        else if( v > hi )
          hi = v;
        }
    F = cs + n;
    }
  return (uint64_t)( hi - lo );
  }

/* the gain the tick was played at goes on the chips it touched */
static void win_stamp( AspCore *c, int64_t P )
  {
  int64_t F = P + c->latency;
  for( int64_t i = 0; i < ASP_TICK; )
    {
    int64_t room;
    WChip *w;
    int64_t *m = win_at( c, F + i, &room, &w );
    if( ! m )
      break;
    w->h.f.out_shift = c->out_shift;
    i += room;
    }
  }

/* --- the moves --- */

/* list a move in the store, so that it can be resumed after a kill */
static void mv_row( AspCore *c, Move *m )
  {
  m->row = 0;
  if( m->id <= 0 )
    return;
  int64_t r = asp_move_add( c->store, m->id, (const int *)&m->from, (const int *)&m->to, m->osrc, m->nsrc,
                            m->now || c->drain, m->st );
  if( r > 0 )
    m->row = r;
  else
    logf_( c, "error", "{\"what\":\"move not listed\"}" );
  }

/* a move comes off the store's list */
static void mv_gone( AspCore *c, Move *m )
  {
  if( m->row )
    asp_move_done( c->store, m->row );
  m->row = 0;
  }

/* a new move, not begun; pos0: where its take starts, in frames */
static Move *mv_add( AspCore *c, int64_t id, int64_t pos0, AspPlace from, int osrc, AspPlace to, int nsrc,
                     const char *st )
  {
  if( c->nmv == c->capmv )
    {
    c->capmv = c->capmv ? 2 * c->capmv : 16;
    c->mv = realloc( c->mv, c->capmv * sizeof *c->mv );
    }

  Move *m = c->mv + c->nmv++;
  memset( m, 0, sizeof *m );
  m->id = id;
  m->now = c->mix_now;
  m->from = from;
  m->to = to;
  m->osrc = osrc;
  m->nsrc = nsrc;
  snprintf( m->st, sizeof m->st, "%s", st );
  m->fc = fmod_( pos0, c->size ) / ASP_TICK;

  return m;
  }

/* how many moves have their take's file open */
static int mv_running( const AspCore *c )
  {
  int n = 0;

  for( int i = 0; i < c->nmv; i++ )
    if( c->mv[i].job )
      n++;
  return n;
  }

/* the move is to begin (or go on, if resumed): its take's file is opened. 1 if it may; 0 if not now, and it is
   tried again later */
static int mv_open( AspCore *c, Move *m )
  {
  int running = mv_running( c );

  if( m->job )
    return 1;
  if( c->tick < m->retry || ( running >= MV_OPEN && ! m->resumed ) )
    return 0;
  if( m->part )
    m->job = asp_job_open( m->part, m->fc * ASP_TICK, 0, -1, m->from, m->osrc, m->to, m->nsrc );
  else
    m->job = asp_job_take( c->store, m->id, 0, -1, m->from, m->osrc, m->to, m->nsrc );

  if( ! m->job )
    {
    m->retry = c->tick + MV_RETRY;
    if( c->drain && ! running )
      m->fails++;
    if( ! m->told )
      logf_( c, "error", "{\"what\":\"the take of a move did not open: it waits\",\"take\":%lld}", (long long)m->id );
    m->told = 1;
    return 0;
    }

  if( m->part )
    unlink( m->part );
  if( m->resumed )
    asp_job_replay( m->job, c->size, (uint32_t)m->k0, m->nw );
  return 1;
  }

/* closing, nothing is running, and still the file will not open: the quit must end, so the move is left for the
   next run. it is listed in the store, and the take's state stays what the loop holds */
static void mv_give_up( AspCore *c )
  {
  for( int i = c->nmv - 1; i >= 0; i-- )
    {
    Move *m = c->mv + i;
    if( m->fails < MV_FAILS )
      continue;
    if( ! m->row )
      mv_row( c, m );
    logf_( c, "error", "{\"what\":\"a move is left for the next run: its take does not open\",\"take\":%lld}",
           (long long)m->id );
    mv_drop( c, i );
    }
  }

/* chip a, which is in the window, is visited by the move: its share goes into the chip */
static void mv_visit( AspCore *c, Move *m, int64_t a, int64_t *cost )
  {
  WChip *w = win_get( c, a );
  int64_t k = fmod_( a, c->chips );
  int r = 0;

  if( ! m->started ) /* it begins now: from here it is listed until done */
    {
    if( ! m->resumed )
      {
      m->k0 = k;
      m->n = m->nw = 0;
      }
    m->started = 1;
    if( ! m->row )
      mv_row( c, m );
    }

  if( ! w )
    r = -1;
  else if( asp_job_wants( m->job, c->size, (uint32_t)k ) )
    r = asp_job_chip( m->job, c->size, (uint32_t)k, w->mix, cost );
  if( m->nw == m->n )
    m->vfirst = a;
  m->n++;
  m->nk = ( k + 1 ) % c->chips;

  if( r < 0 )
    {
    logf_( c, "error", "{\"what\":\"level move failed\"}" );
    m->bad = 1;
    }
  if( r != 0 )
    {
    m->fin = 1;
    asp_job_free( m->job ); /* its file is not needed again */
    m->job = NULL;
    }
  }

/* may this move that has not begun begin on chip a (k its number in the loop; acur the chip under the head)? a
   normal move begins on the chip its take starts on, when the output reaches it (the next pass); a NOW move (every
   move, when draining) on the chip under the head, one NOW at a time unless draining. only while the tick has
   budget: a move that has begun is never held back */
static int mv_may_begin( const AspCore *c, const Move *m, int64_t a, int64_t k, int64_t acur, int64_t cost,
                         int imm_run )
  {
  (void)cost;
  if( m->resumed )
    return k == m->nk; /* it had begun: it goes on where it was */
  if( now_ms() - c->t_tick >= c->budget_ms )
    return 0; /* a started move is never cut short; this only holds back those not yet begun */
  if( m->now || c->drain )
    return a >= acur && ( c->drain || ! imm_run );
  return k == m->fc;
  }

/* the moves visit the chips the next output tick plays (the front of the window, before they are played, so an
   insert is heard at once); the record head stamps the chips it enters with the iteration. a move that has begun
   goes on with the next chip in the head's order, so a resume can replay it */
static void win_enter( AspCore *c, int64_t P )
  {
  if( ! c->win_on )
    return;
  /* the chips the next output tick plays */
  int64_t acur = chip_of( c, P + c->latency ), ahi = chip_of( c, P + c->latency + ASP_TICK - 1 ),
          cost = 0;

  mv_give_up( c );
  for( int i = c->nmv - 1; i >= 0; i-- ) /* a move opened and found to have nothing (more) to do */
    {
    int64_t left = c->mv[i].started || ! c->mv[i].job ? 1 : asp_job_cells_left( c->mv[i].job, c->size );
    if( left <= 0 )
      {
      c->mv[i].bad = left < 0;
      mv_finish( c, i );
      }
    }

  int imm_run = 0;
  for( int i = 0; i < c->nmv; i++ )
    if( c->mv[i].started && ! c->mv[i].fin && ( c->mv[i].now || c->drain ) )
      imm_run++;

  /* the record head enters chips: they take this iteration */
  for( int64_t r = chip_of( c, P + ASP_TICK - 1 ); c->w_enter <= r;
       c->w_enter++ )
    {
    WChip *w = win_get( c, c->w_enter );
    if( w )
      w->h.f.iter = c->iter;
    }

  if( acur < c->v_enter ) /* NOW on a chip already visited: it begins on the chip being played */
    for( int i = 0; i < c->nmv; i++ )
      {
      Move *m = c->mv + i;
      if( m->started || ! ( m->now || c->drain ) ||
          ! mv_may_begin( c, m, acur, fmod_( acur, c->chips ), acur, cost, imm_run ) || ! mv_open( c, m ) )
        continue;
      if( asp_job_cells_left( m->job, c->size ) <= 0 )
        continue; /* nothing to do: it goes at the next tick */
      mv_visit( c, m, acur, &cost );
      imm_run++;
      }

  while( c->v_enter <= ahi )
    {
    int64_t a = c->v_enter++, k = fmod_( a, c->chips );
    for( int pass = 0; pass < 2; pass++ ) /* normal moves first, then the immediate */
      for( int i = 0; i < c->nmv; i++ )
        {
        Move *m = c->mv + i;
        int imm = m->now || c->drain;
        if( m->fin || imm != pass )
          continue;
        if( m->started ? m->nk != k : ! mv_may_begin( c, m, a, k, acur, cost, imm_run ) || ! mv_open( c, m ) )
          continue;
        if( ! m->started && asp_job_cells_left( m->job, c->size ) <= 0 )
          continue;
        if( ! m->started && imm )
          imm_run++;
        mv_visit( c, m, a, &cost );
        }
    }
  }

/* closing: every move runs as NOW until none is left */
void asp_core_drain( AspCore *c )
  {
  c->drain = 1;
  }

/* forget the peak: the next lookahead finds the gain the loop needs now */
void asp_core_gainreset( AspCore *c )
  {
  c->peak = 0;
  } /* the next lookahead finds the gain the loop needs now */

void asp_core_flush( AspCore *c )
  {
  win_flush( c );
  }

/* how many moves are queued or running */
int asp_core_moves( const AspCore *c )
  {
  return c->nmv;
  }

/* is a move waiting on this take: 0 no, 1 a normal one, 2 a NOW one */
int asp_core_pending( const AspCore *c, int64_t id )
  {
  for( int i = 0; i < c->nmv; i++ )
    if( c->mv[i].id == id )
      return c->mv[i].now ? 2 : 1;
  return 0;
  }

/* returns 1 if a move holds the change (the store takes the new state when it completes), 0 if nothing is to be
   moved (the caller stores it) */
static int queue_move( AspCore *c, LoopTake *t, AspPlace from, AspPlace to, int in_from, int in_to, const char *st )
  {
  AspPlace f = in_from ? from : (AspPlace)ASP_PLACE_OFF, g = in_to ? to : (AspPlace)ASP_PLACE_OFF;

  for( int i = c->nmv - 1; i >= 0; i-- ) /* not begun yet: it goes to the new place instead */
    {
    Move *m = c->mv + i;
    if( m->id != t->id )
      continue;
    if( m->started || m->resumed )
      break;
    /* a move not begun can still be changed. a new take's correction is listed already: its row is changed with it */
    m->to = g;
    snprintf( m->st, sizeof m->st, "%s", st );
    if( c->mix_now )
      m->now = 1;
    if( asp_place_eq( m->from, m->to ) && m->osrc == m->nsrc ) /* back where it came from: nothing is left to do */
      {
      mv_finish( c, i );
      return 1;
      }
    if( m->row && asp_move_change( c->store, m->row, (const int *)&m->to, m->now, m->st ) )
      logf_( c, "error", "{\"what\":\"move not changed in the list\",\"take\":%lld}", (long long)m->id );
    return 1;
    }

  if( asp_place_eq( f, g ) )
    return 0;
  int v = t->mono ? t->src : -1; /* a mono take is one channel of what is stored */
  mv_add( c, t->id, t->off * RATE, f, v, g, v, st );
  return 1;
  }

/* --- automix --- */

/* give a take a new place and in/out state: log it, and queue the move or store the state */
static void change( AspCore *c, LoopTake *t, AspPlace to, int in, const char *why )
  {
  AspPlace from = t->now;
  int was = t->in;
  char st[300];

  t->now = to;
  t->in = in;
  state_json( t, in ? "mix" : "off", st, sizeof st );

  logf_( c, "relevel",
         "{\"take\":%lld,\"iter\":%lld,\"off\":%lld,\"why\":\"%s\",\"lev\":[%d,%d],\"flip\":%d,\"in\":%d,\"mixed\":%d,"
         "\"gsh\":%d,\"pan\":%d}",
         (long long)t->id, (long long)t->iter, (long long)t->off, why, to.l == ASP_LEV_OFF ? -1 : to.l,
         to.r == ASP_LEV_OFF ? -1 : to.r, to.flip, in, to.mixed, to.gsh, to.pan );

  if( ! ( c->cfg.feed && queue_move( c, t, from, to, was, in, st ) ) )
    asp_take_set_state( c->store, t->id, st, "aspace", c->tick );
  }

/* do two takes share any part of the loop */
static int overlaps( AspCore *c, const LoopTake *a, const LoopTake *b )
  {
  int64_t sz = c->size, as = a->off * RATE % sz, bs = b->off * RATE % sz;
  if( a->len >= sz || b->len >= sz )
    return 1;
  return ( ( bs - as + sz ) % sz ) < a->len || ( ( as - bs + sz ) % sz ) < b->len;
  }

/* overlap: a take goes out of the loop when n newer takes have overlapped it. (fading, when it comes, is an
   envelope.) */
static void automix_new( AspCore *c, LoopTake *nt )
  {
  if( c->cfg.automix.mode != ASP_AUTOMIX_OVERLAP )
    return;
  int n = c->cfg.automix.n < 1 ? 1 : c->cfg.automix.n;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( t == nt || ! t->in || t->now.mixed || ! overlaps( c, t, nt ) )
      continue; /* a take with a mix of its own is left alone */
    if( ++t->overlaps >= n )
      change( c, t, t->now, 0, "overlap" );
    }
  }

/* take a new profile and settings text, apply it and keep it in the store */
void asp_core_settings( AspCore *c, const char *profile, const char *text )
  {
  char st[1300];
  snprintf( c->profile, sizeof c->profile, "%s", profile ? profile : "" );
  snprintf( c->settings, sizeof c->settings, "%s", text ? text : "" );
  apply_text( c, c->settings );
  snprintf( st, sizeof st, "{\"profile\":\"%s\",\"settings\":\"%s\"}", c->profile, c->settings );
  asp_take_set_state( c->store, 0, st, "aspace", c->tick );
  logf_( c, "settings", "{\"profile\":\"%s\",\"settings\":\"%s\"}", c->profile, c->settings );
  }

/* the name of the profile in use */
const char *asp_core_profile( const AspCore *c )
  {
  return c->profile;
  }

/* the settings text in use */
const char *asp_core_settings_text( const AspCore *c )
  {
  return c->settings;
  }

/* a generated track for a space that is running (a5click, a5import): the take was written under tmp/. it is kept as
   a take of its own, in the 90000 series (90001, 90002 ... : the next one free, the old negative iterations
   counting as 90000 - n); in puts it into the loop as well (behind the head, like any other change). a click is the
   loop long and mono */
int64_t asp_core_gen_add( AspCore *c, int64_t *iter, const char *part, const char *kind, const char *style, int ll,
                          int lr, int in )
  {
  char path[1300], st[500];
  AspTake k;
  AspHdr h;
  uint64_t fr;
  int ch, click = ! strcmp( kind, "click" );

  snprintf( path, sizeof path, "%s/tmp/%s", asp_dir( c->store ), part );
  if( strchr( part, '/' ) || asp_take_header( path, &h ) || ! h.finished || h.channels < 1 || h.channels > 2 ||
      h.rate != RATE )
    return -1;
  fr = h.frames;
  ch = h.channels;
  if( click && ( (int64_t)fr != c->size || ch != 1 ) )
    return -1;

  if( *iter <= 0 )
    for( *iter = 90001;; ( *iter )++ )
      {
      int used = 0;
      for( int i = 0; i < c->nlt; i++ )
        if( c->lt[i].off == 0 && ( c->lt[i].iter == *iter || c->lt[i].iter == 90000 - *iter ) )
          used = 1;
      AspTake at = { .iter = *iter }; /* a file a killed run left there, with no row yet, is somebody's too */
      char there[1200];
      snprintf( at.artist, sizeof at.artist, "%s", asp_artist( c->store ) );
      if( ! used && ! asp_take_path( c->store, &at, there, sizeof there ) && ! access( there, F_OK ) )
        used = 1;
      if( ! used )
        break;
      }

  LoopTake lt;
  memset( &lt, 0, sizeof lt );
  lt.iter = *iter;
  lt.len = (int64_t)fr;
  lt.mono = ch == 1;
  lt.peak = -1;
  lt.gen = 1;
  lt.in = in;
  lt.now = lt.base = ( AspPlace ){ ll, lr, 0, 0, 0, 0 };
  snprintf( lt.gtail, sizeof lt.gtail, ",\"generated\":\"%.8s\"%s%.20s%s", kind, click ? ",\"style\":\"" : "",
            click ? style : "", click ? "\"" : "" );
  state_json( &lt, in ? "mix" : "off", st, sizeof st );

  if( asp_take_adopt( c->store, *iter, 0, path, in ? "mix" : "off", "", c->tick, &k ) )
    return -1; /* no state until the move is done */
  if( asp_take_peak( c->store, k.id, -1, &lt.peak ) )
    lt.peak = 0;
  lt.id = k.id;

  LoopTake *t = lt_add( c );
  *t = lt;
  if( click )
    logf_( c, "click_added", "{\"take\":%lld,\"style\":\"%s\",\"in\":%d}", (long long)k.id, style, in );
  else
    logf_( c, "take_imported", "{\"take\":%lld,\"iter\":%lld,\"len\":%lld,\"mono\":%d,\"in\":%d}", (long long)k.id,
           (long long)*iter, (long long)fr, ch == 1, in );

  if( ! ( in && c->cfg.feed && queue_move( c, t, (AspPlace)ASP_PLACE_OFF, t->now, 0, 1, st ) ) )
    asp_take_set_state( c->store, k.id, st, "aspace", c->tick );
  return k.id;
  }

/* every click a5click made goes out of the loop (they stay in the store as takes) */
int asp_core_click_clear( AspCore *c )
  {
  int n = 0;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( ! t->in || ! strstr( t->gtail, "\"click\"" ) )
      continue;
    change( c, t, t->now, 0, "clear" );
    n++;
    }
  logf_( c, "click_cleared", "{\"takes\":%d}", n );
  return n;
  }

/* take the takes out of the loop (the generated ones only if all); returns how many */
int asp_core_wipe( AspCore *c, int all )
  {
  int n = 0;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( ! t->in || ( t->gen && ! all ) )
      continue;
    change( c, t, t->now, 0, "wipe" );
    n++;
    }
  logf_( c, "wipe", "{\"takes\":%d,\"all\":%d}", n, all );
  return n;
  }

/* a person's change to the mix of takes: gain and pan are absolute; a mute takes the take out of the loop (its mix
   is kept and can still be changed); play puts it back at its mix. a take with an explicit gain or pan is then left
   alone by the automix */
int asp_core_mix( AspCore *c, int64_t iter, int64_t off, const AspMixCmd *m )
  {
  int hit = 0;

  c->mix_now = m->now;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( t->iter != iter || ( off >= 0 && t->off != off ) )
      continue;
    hit++;
    AspPlace to = t->now;
    int in = t->in;
    if( m->set_gain || m->set_pan )
      {
      int g, p;
      asp_place_to_mix( t->now, t->mono, &g, &p );
      if( m->set_gain == 1 )
        g = m->gsh; /* 2: keep what it has, now as a mix of its own */
      if( m->set_pan == 1 )
        p = m->pan;
      g = g < ASP_GSH_MIN ? ASP_GSH_MIN : g > ASP_GSH_MAX ? ASP_GSH_MAX : g;
      p = p < -ASP_PAN_MAX ? -ASP_PAN_MAX : p > ASP_PAN_MAX ? ASP_PAN_MAX : p;
      to = ( AspPlace ){ 0, 0, 0, g, p, 1 };
      }
    if( m->act == ASP_MIX_MUTE )
      in = 0;
    else if( m->act == ASP_MIX_PLAY )
      in = 1;
    else if( m->act == ASP_MIX_TOGGLE )
      in = ! t->in;
    if( asp_place_eq( to, t->now ) && in == t->in && ! m->now )
      continue;
    change( c, t, to, in, "mix" );
    }

  c->mix_now = 0;
  return hit;
  }

/* --- undo: no rebuild, no safe mode. each is a mix change like any other, so it trails the head (or is heard at
   once with now) --- */

/* the most recent take that was recorded (not generated) and is still in the loop */
static LoopTake *last_recorded( AspCore *c, int want_in )
  {
  LoopTake *b = NULL;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( ! t->gen && ( t->in || ! want_in ) && ( ! b || t->id > b->id ) )
      b = t;
    }
  return b;
  }

typedef struct
  {
  AspCore *c;
  int64_t iter[64], off[64];
  int ns, active;
  int64_t back[64];
  int nb;
  } Und;

/* read the log for undo: which takes the automix took out because of the ones being undone */
static void und_cb( int64_t seq, int64_t tick, const char *actor, const char *type, const char *args, void *u )
  {
  Und *d = u;
  (void)seq;
  (void)tick;
  (void)actor;
  if( ! strcmp( type, "end" ) )
    {
    int64_t it = 0, of = 0;
    const char *p;
    if( ( p = strstr( args, "\"iter\":" ) ) )
      it = atoll( p + 7 );
    if( ( p = strstr( args, "\"off\":" ) ) )
      of = atoll( p + 6 );
    d->active = 0;
    for( int i = 0; i < d->ns; i++ )
      if( d->iter[i] == it && d->off[i] == of )
        d->active = 1;
    return;
    }
  if( strcmp( type, "relevel" ) )
    return;
  const char *p = strstr( args, "\"take\":" );
  if( ! p )
    return;
  int64_t id = atoll( p + 7 );
  if( d->active && strstr( args, "\"why\":\"overlap\"" ) )
    {
    if( d->nb < 64 )
      d->back[d->nb++] = id;
    return;
    }
  for( int i = 0; i < d->nb; i++ )
    if( d->back[i] == id )
      d->back[i] = -1; /* changed by hand since: leave it as it is */
  }

/* the last take (or every take of the last iteration) goes out of the loop, and the takes the automix took out because
   of it come back. returns how many takes went out; -1 if there is nothing to undo */
int asp_core_undo( AspCore *c, int whole_iter, int now )
  {
  LoopTake *l = last_recorded( c, 1 );
  if( ! l )
    return -1;

  Und *d = calloc( 1, sizeof *d );
  d->c = c;
  int64_t it = l->iter, id = l->id;
  int out = 0;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    if( t->gen || ! t->in || ! ( whole_iter ? t->iter == it : t->id == id ) || d->ns == 64 )
      continue;
    d->iter[d->ns] = t->iter;
    d->off[d->ns] = t->off;
    d->ns++;
    }

  asp_log_since( c->store, 0, und_cb, d );
  c->mix_now = now;
  for( int i = 0; i < c->nlt; i++ )
    {
    LoopTake *t = c->lt + i;
    for( int k = 0; k < d->ns; k++ )
      if( t->iter == d->iter[k] && t->off == d->off[k] )
        {
        change( c, t, t->now, 0, "undo" );
        out++;
        break;
        }
    }

  for( int k = 0; k < d->nb; k++ )
    for( int i = 0; i < c->nlt; i++ )
      if( c->lt[i].id == d->back[k] && ! c->lt[i].in )
        {
        change( c, c->lt + i, c->lt[i].now, 1, "undo" );
        break;
        }

  c->mix_now = 0;
  logf_( c, "undo", "{\"takes\":%d,\"back\":%d,\"whole\":%d}", out, d->nb, whole_iter );
  free( d );
  return out;
  }

/* keep mode: mix or mute (toggle) the most recent take, whatever it is */
int asp_core_toggle_last( AspCore *c, int now )
  {
  LoopTake *t = last_recorded( c, 0 );
  if( ! t )
    return -1;
  c->mix_now = now;
  change( c, t, t->now, ! t->in, "mix" );
  c->mix_now = 0;
  return 0;
  }

/* the loop's mix as it was at a log point, applied as changes: takes recorded since go out, the others take the
   place and in/out state they had then. nothing is rebuilt and safe is not needed */
typedef struct
  {
  AspCore *c;
  int changed;
  } Rst;

/* one take as it was at the log point: change it back if it differs */
static void rst_cb( int64_t id, const char *json, void *u )
  {
  Rst *r = u;
  AspTakeState st;
  if( ! id )
    return;
  for( int i = 0; i < r->c->nlt; i++ )
    {
    LoopTake *t = r->c->lt + i;
    if( t->id != id )
      continue;
    asp_parse_state( json, &st );
    AspPlace to = { st.l, st.r, st.flip, st.gsh, st.pan, st.mixed };
    int in = strcmp( st.status, "off" ) != 0;
    t->mark = 1;
    if( ! ( asp_place_eq( to, t->now ) && in == t->in ) )
      {
      change( r->c, t, to, in, "undo" );
      r->changed++;
      }
    return;
    }
  }

/* put the mix back as it was at log point seq; returns how many takes changed */
int asp_core_restore( AspCore *c, int64_t seq, int now )
  {
  Rst r = { c, 0 };
  for( int i = 0; i < c->nlt; i++ )
    c->lt[i].mark = 0;
  c->mix_now = now;
  asp_fold( c->store, seq, rst_cb, &r );
  for( int i = 0; i < c->nlt; i++ )
    if( ! c->lt[i].mark && c->lt[i].in )
      {
      change( c, c->lt + i, c->lt[i].now, 0, "undo" );
      r.changed++;
      }
  c->mix_now = 0;
  logf_( c, "restore", "{\"to\":%lld,\"changed\":%d}", (long long)seq, r.changed );
  return r.changed;
  }

/* call cb for every take in memory; returns how many there are */
int asp_core_takes( const AspCore *c, void ( *cb )( void *, const AspCoreTake * ), void *u )
  {
  for( int i = 0; i < c->nlt; i++ )
    {
    const LoopTake *t = c->lt + i;
    AspCoreTake o;
    o.id = t->id;
    o.iter = t->iter;
    o.off = t->off;
    o.len = t->len;
    o.in = t->in;
    o.mono = t->mono;
    o.mixed = t->now.mixed;
    asp_place_to_mix( t->now, t->mono, &o.gsh, &o.pan );
    o.pending = asp_core_pending( c, t->id );
    cb( u, &o );
    }
  return c->nlt;
  }

/* the takes that start in iterations from..to, each with its levels; the take in progress last (open, no id yet) */
int asp_core_map( const AspCore *c, int64_t from, int64_t to, AspMapCb cb, void *u )
  {
  int k = 0;
  uint8_t buf[16384];
  for( int i = 0; i < c->nlt; i++ )
    {
    const LoopTake *t = c->lt + i;
    AspCoreTake o;
    if( t->iter < from || t->iter > to )
      continue;
    o.id = t->id;
    o.iter = t->iter;
    o.off = t->off;
    o.len = t->len;
    o.in = t->in;
    o.mono = t->mono;
    o.mixed = t->now.mixed;
    asp_place_to_mix( t->now, t->mono, &o.gsh, &o.pan );
    o.pending = asp_core_pending( c, t->id );
    cb( u, &o, 0, buf, asp_peaks_get( c->store, t->id, buf, sizeof buf ) );
    k++;
    }
  if( c->enc && c->t_iter >= from && c->t_iter <= to )
    {
    AspCoreTake o = { 0 };
    o.iter = c->t_iter;
    o.off = c->t_off;
    o.len = c->t_frames;
    o.in = c->t_feed;
    cb( u, &o, 1, c->pk.v, c->pk.n );
    k++;
    }
  return k;
  }

/* qsort order for iteration numbers, highest first */
static int cmp_desc( const void *a, const void *b )
  {
  int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return x < y ? 1 : x > y ? -1 : 0;
  }

/* the map of the n highest iterations above a number */
int asp_core_map_high( const AspCore *c, int64_t above, int n, AspMapCb cb, void *u )
  {
  int64_t *its = malloc( ( c->nlt + 1 ) * sizeof *its );
  int m = 0, k = 0;
  if( ! its )
    return 0;
  for( int i = 0; i < c->nlt; i++ )
    if( c->lt[i].iter > above )
      its[m++] = c->lt[i].iter;
  qsort( its, m, sizeof *its, cmp_desc );
  int d = 0;
  for( int i = 0; i < m; i++ )
    if( ! i || its[i] != its[i - 1] )
      its[d++] = its[i]; /* distinct, highest first */
  if( d > n )
    d = n;
  for( int i = d - 1; i >= 0; i-- )
    k += asp_core_map( c, its[i], its[i], cb, u );
  free( its );
  return k;
  }

/* set the automix mode and its numbers */
void asp_core_automix( AspCore *c, int mode, int n, int each )
  {
  c->cfg.automix.mode = mode;
  c->cfg.automix.n = n;
  c->cfg.automix.each = each;
  logf_( c, "automix", "{\"mode\":%d,\"n\":%d,\"each\":%d}", mode, n, each );
  }

/* --- takes --- */

/* put frames of the open take into the loop, at the given level on both sides */
static void take_feed( AspCore *c, const int32_t *pcm, int64_t n, int lev )
  {
  if( c->t_feed && n > 0 )
    win_level( c, c->t_sec * RATE + c->t_frames, pcm, n, ASP_LEV_OFF, ASP_LEV_OFF, lev, lev );
  }

/* frames of a take, from its start, counted so that frame 0 is the start of its second of the loop */
static int take_put( AspCore *c, const int32_t *pcm, int64_t n )
  {
  double t0 = now_ms();
  asp_pk_add( &c->pk, pcm, n, c->t_frames, c->t_fix );
  int rc = asp_tw_put( c->enc, pcm, (unsigned)n ); /* both channels, as they came: what was heard is kept */
  lap( c, "take_write", &t0 );
  if( c->t_fix >= 0 ) /* one channel, put in the middle as it comes: no stereo, no conversion */
    {
    int32_t d[2 * 4096];
    for( int64_t i = 0; i < n && c->t_feed; i += 4096 )
      {
      int64_t k = n - i < 4096 ? n - i : 4096;
      for( int64_t j = 0; j < k; j++ )
        d[2 * j] = d[2 * j + 1] = pcm[2 * ( i + j ) + c->t_fix];
      win_level( c, c->t_sec * RATE + c->t_frames + i, d, k, ASP_LEV_OFF, ASP_LEV_OFF, c->cfg.mono_lev,
                 c->cfg.mono_lev );
      }
    }
  else
    take_feed( c, pcm, n, 0 );
  c->t_frames += n;
  return rc;
  }

/* which of the two inputs the gate hears now, as bits */
static unsigned heard( AspCore *c )
  {
  return ( asp_gate_active( c->gate, 0 ) ? 1u : 0u ) | ( asp_gate_active( c->gate, 1 ) ? 2u : 0u );
  }

/* a peak as dB below full scale, for the log and the thresholds */
static double level_db( int64_t p )
  {
  return p ? 20 * log10( p / 2147483648.0 ) : -200;
  }

/* the take is over: decide mono and where it sits, store it, and bring the loop to match. nothing here reads the take:
   what the header counted while it was recorded is enough */
static void take_end_( AspCore *c, const int32_t *last )
  {
  AspTake tk;
  AspHdr h;

  if( last )
    take_put( c, last, ASP_TICK );
  int bad = asp_tw_close( c->enc, c->t_damaged, &h );
  c->enc = NULL;
  uint32_t pk = h.peak[0] > h.peak[1] ? h.peak[0] : h.peak[1];

  /* not worth keeping: a bump (told the instrument's lowest note, most of the take lies below it), or a take that never
     reaches the quietest level worth keeping. it is not stored, and it is taken out of the loop again */

  double share = asp_gate_event_share( c->gate, 1 );
  double pkdb = level_db( pk );
  int is_bump = c->cfg.lowcut > 30 && asp_gate_lowcut( c->gate ) > 30 && share < asp_gate_dominance( c->gate );
  int is_quiet = c->cfg.minpeak < 0 && pkdb < c->cfg.minpeak;
  if( ! bad && ( is_bump || is_quiet ) )
    {
    if( c->t_feed ) /* it was fed into the loop as it came: take it out again (the open file outlives its name) */
      {
      AspPlace fed = c->t_fix >= 0 ? ( AspPlace ){ c->cfg.mono_lev, c->cfg.mono_lev, 0 } : ( AspPlace ){ 0, 0, 0 };
      Move *m = mv_add( c, -1, c->t_sec * RATE, fed, c->t_fix, (AspPlace)ASP_PLACE_OFF, -1, "" );
      m->job = asp_job_open( c->part, c->t_sec * RATE, 0, -1, m->from, m->osrc, m->to, m->nsrc );
      if( ! m->job )
        m->part = strdup( c->part ); /* no file to be had just now: it is kept until there is */
      if( m->job )
        unlink( c->part );
      }
    else
      unlink( c->part );
    logf_( c, "discarded",
           "{\"iter\":%lld,\"off\":%lld,\"len\":%lld,\"share\":%.3f,\"why\":\"%s\",\"peak_db\":[%.1f,%.1f]}",
           (long long)c->t_iter, (long long)c->t_off, (long long)c->t_frames, share, is_bump ? "bump" : "quiet",
           level_db( h.peak[0] ), level_db( h.peak[1] ) );
    c->gone = c->tick;
    return;
    }

  int src = asp_hdr_mono( &h, c->cfg.mono_detect ), mono = src >= 0;
  if( ! mono )
    src = 0;

  int swap = c->cfg.automix.mode == ASP_AUTOMIX_SWAP;
  if( swap && c->swap_n++ && ( c->cfg.automix.each || (int64_t)c->t_iter != c->swap_iter ) )
    c->swap_flip = ! c->swap_flip; /* the first take goes left / unflipped */
  c->swap_iter = c->t_iter;

  AspPlace live = c->t_fix >= 0 ? ( AspPlace ){ c->cfg.mono_lev, c->cfg.mono_lev, 0 } : ( AspPlace ){ 0, 0, 0 },
           fin = { 0, 0, 0 };
  if( mono )
    {
    if( swap )
      fin = c->swap_flip ? ( AspPlace ){ ASP_LEV_OFF, 0, 0 } : ( AspPlace ){ 0, ASP_LEV_OFF, 0 };
    else
      fin = ( AspPlace ){ c->cfg.mono_lev, c->cfg.mono_lev, 0 };
    }
  else if( swap )
    fin.flip = c->swap_flip;

  LoopTake lt = { 0 };
  lt.iter = c->t_iter;
  lt.off = c->t_off;
  lt.len = c->t_frames;
  lt.mono = mono;
  lt.src = src;
  lt.peak = mono ? h.peak[src] : pk;
  lt.now = lt.base = fin;
  lt.in = c->t_feed;
  char st[300];
  state_json( &lt, lt.in ? "mix" : "off", st, sizeof st );

  if( bad || asp_take_adopt( c->store, c->t_iter, c->t_off, c->part, lt.in ? "mix" : "off", "", c->tick, &tk ) )
    {
    logf_( c, "error", "{\"what\":\"take not stored\",\"iter\":%lld,\"off\":%lld,\"part\":\"%s\"}",
           (long long)c->t_iter, (long long)c->t_off, c->part );
    return;
    }

  lt.id = tk.id;
  asp_peaks_set( c->store, tk.id, c->pk.v, c->pk.n );
  LoopTake *t = lt_add( c );
  *t = lt;
  t->ready_pass = c->pass + 1;

  int held = 0; /* a move holds the take's state until it is done */
  if( c->t_feed ) /* the live feed heard it one way; the loop is to hear it as decided */
    {
    int osrc = c->t_fix >= 0 ? c->t_fix : -1, nsrc = mono ? src : -1;
    if( osrc != nsrc || fin.l != live.l || fin.r != live.r || fin.flip != live.flip )
      {
      Move *m = mv_add( c, tk.id, c->t_off * RATE, live, osrc, fin, nsrc, st );
      mv_row( c, m );
      held = 1; /* it is in the tank already (live), so it is listed now, not when it starts */
      }
    }
  if( ! held )
    asp_take_set_state( c->store, tk.id, st, "aspace", c->tick );

  logf_( c, "end",
         "{\"take\":%lld,\"iter\":%lld,\"off\":%lld,\"len\":%lld,\"peak_db\":[%.1f,%.1f],\"clips\":[%lld,%lld],"
         "\"damaged\":%d,\"mono\":%d,\"src\":%d,\"flip\":%d,\"in\":%d}",
         (long long)tk.id, (long long)c->t_iter, (long long)c->t_off, (long long)c->t_frames, level_db( h.peak[0] ),
         level_db( h.peak[1] ), (long long)h.clips[0], (long long)h.clips[1], c->t_damaged, mono, src, fin.flip,
         c->t_feed );
  automix_new( c, t );
  c->gone = c->tick;
  }

/* open a take at loop position off; scan is where in the tick the sound starts (negative: pre-roll) */
static int take_new( AspCore *c, int64_t off, int64_t scan, int wrapped )
  {
  AspTake dummy;
  int64_t sec = off / RATE, mod = off % RATE;
  int tries = 1000;

  while( tries-- && ! asp_take_find( c->store, (int64_t)c->iter, sec, &dummy ) )
    {
    ++c->iter; /* that take exists: the next iteration */
    }

  double t0 = now_ms();
  if( asp_tmp_path( c->store, c->part, sizeof c->part ) )
    return -1;
  c->t_in = c->cfg.input;
  c->t_fix = c->t_in == 1 ? 0 : c->t_in == 2 ? 1 : -1;
  c->enc = asp_tw_open( c->part, asp_artist_id( c->store ), 2, RATE, c->t_in ); /* both channels, whatever was told */
  lap( c, "take_open", &t0 ); /* making the file: on a card it can wait behind the keeper's sync */
  if( ! c->enc )
    return -1;

  c->t_iter = (int64_t)c->iter;
  c->t_sec = sec;
  c->t_off = sec;
  c->t_frames = 0;
  c->t_wrapped = wrapped;
  c->t_damaged = 0;
  c->shh = 0;
  asp_pk_reset( &c->pk );
  c->t_feed = c->cfg.feed && c->cfg.automix.mode != ASP_AUTOMIX_KEEP; /* keep: stored, not put into the loop */
    {
    int32_t z[2 * 4096] = { 0 }; /* frame 0 of a take is the start of its second */
    for( int64_t n = mod; n > 0; n -= 4096 )
      {
      int64_t k = n < 4096 ? n : 4096;
      asp_tw_put( c->enc, z, (unsigned)k );
      c->t_frames += k;
      }
    }

  if( scan < 0 && c->have_prev ) /* a pre-roll reaches back into the tick before */
    {
    take_put( c, c->prev + 2 * ( ASP_TICK + scan ), -scan );
    scan = 0;
    }
  take_put( c, c->cur + 2 * scan, ASP_TICK - scan );

  c->born = c->tick;
    {
    const char *nm = strrchr( c->part, '/' ); /* the part is named so a recovery can find a take that never ended */
    logf_( c, "new", "{\"iter\":%lld,\"off\":%lld,\"wrapped\":%d,\"part\":\"%s\"}", (long long)c->t_iter,
           (long long)c->t_off, wrapped, nm ? nm + 1 : c->part );
    }
  return 0;
  }

/* --- phases --- */

/* start the hunt for the round trip again */
static void sync_begin( AspCore *c )
  {
  win_flush( c );
  if( c->sync )
    asp_sync_free( c->sync );
  c->sync = asp_sync_new( &c->cfg.sync );
  c->sync_k = 0;
  c->phase = 0;
  logf_( c, "sync_start", "{\"level_shift\":%d}", asp_sync_level( c->sync ) );
  }

/* one tick of the hunt: play the signal and, after five ticks, look for it in what came back */
static void sync_tick( AspCore *c, const int32_t *in, int32_t *out )
  {
  int k = c->sync_k;
  if( k == 0 )
    asp_sync_out( c->sync, c->sync_out );
  memcpy( out, c->sync_out + (size_t)k * 2 * ASP_TICK, sizeof( int32_t ) * 2 * ASP_TICK );
  memcpy( c->sync_in + (size_t)k * 2 * ASP_TICK, in, sizeof( int32_t ) * 2 * ASP_TICK );

  if( k == 4 )
    {
    int r = asp_sync_in( c->sync, c->sync_in );
    const AspSyncResult *res = asp_sync_result( c->sync );
    if( r == 1 && ! win_fits( c, res->frames ) )
      {
      logf_( c, "sync_failed", "{\"what\":\"the loop is too short for the round trip\",\"frames\":%lld}",
             (long long)res->frames );
      sync_begin( c );
      return;
      }
    if( r == 1 )
      {
      c->latency = res->frames;
      c->origin = c->tick + 1; /* the loop starts at its top on the next tick */
      c->hush = c->origin + c->latency / ASP_TICK + 5; /* the sync still in flight comes back first */
      c->phase = 1;
      c->gate_ready = 0;
      c->have_prev = 0; /* (newt stays: the iteration moves on only if a take is in it) */
      logf_( c, "sync_found",
             "{\"frames\":%lld,\"inverted\":%d,\"channel\":%d,\"out_shift\":%d,\"in_peak_shift\":%d,\"seconds\":%d,"
             "\"spread\":%d}",
             (long long)res->frames, res->inverted, res->channel, res->out_shift, res->in_peak_shift, res->seconds,
             res->spread );
      return;
      }
    if( r < 0 )
      {
      logf_( c, "sync_failed", "{\"seconds\":%d,\"spread\":%d}", res->seconds, res->spread );
      sync_begin( c ); /* start the hunt again from the quiet end */
      return;
      }
    }

  c->sync_k = ( k + 1 ) % 5;
  }

/* end the open take, timed */
static void take_end( AspCore *c, const int32_t *last )
  {
  double t = now_ms();
  take_end_( c, last );
  lap( c, "take_end", &t );
  }

/* one tick of normal running: window, gate, moves, take, output */
static void play_tick( AspCore *c, const int32_t *in, int32_t *out )
  {
  int64_t rel = c->tick - c->origin, recpos = ( rel * ASP_TICK ) % c->size, scan = ASP_TICK;
  int track = c->enc != NULL;
  double t0 = now_ms();
  c->t_tick = t0;
  memcpy( c->cur, in, sizeof c->cur );
  win_advance( c, rel * ASP_TICK );
  lap( c, "window", &t0 );

  if( c->gate_relearn && ! track )
    {
    c->gate_relearn = 0;
    c->gate_ready = 0;
    logf_( c, "gate_reset", "{}" );
    }
  if( c->tick > c->hush )
    {
    if( ! c->gate_ready )
      {
      asp_gate_reset( c->gate );
      c->gate_ready = 1;
      logf_( c, "gate", "{\"msg\":\"learning\"}" );
      }
    asp_gate_switch( c->gate, c->cur, c->have_prev ? c->prev : NULL, ASP_TICK, ! track || c->born + 1 >= c->tick );
    scan = asp_gate_scan( c->gate, c->cur, ASP_TICK );
    if( track )
      asp_tw_active( c->enc, heard( c ) );
    }
  else
    c->gate_ready = 0;
  lap( c, "gate", &t0 );

  /* the tick before went whole to the take that just ended; do not write any of it again */
  if( scan < 0 && c->gone && c->gone + 1 == c->tick )
    scan = 0;
  int64_t off = ( recpos + c->size + scan ) % c->size;

  if( recpos < ASP_TICK ) /* the top of a pass */
    {
    if( c->newt )
      ++c->iter;
    logf_( c, "top", "{\"iter\":%llu,\"peak\":%llu,\"take\":%d,\"load\":%.0f,\"moves\":%d}",
           (unsigned long long)c->iter, (unsigned long long)c->peak, track, c->load_max, c->nmv );
    c->load_max = 0;
    c->newt = track;
    lap( c, "top", &t0 );
    }
  win_enter( c, rel * ASP_TICK );
  lap( c, "moves", &t0 );

  if( c->live && c->tick > c->hush && scan < ASP_TICK )
    {
    if( track )
      take_put( c, c->cur, ASP_TICK );
    else if( ! take_new( c, off, scan, ( recpos + scan ) < 0 ) )
      {
      c->newt = 1;
      asp_tw_active( c->enc, heard( c ) );
      }
    c->shh = 0;
    }
  else if( track && ++c->shh < HANG )
    take_put( c, c->cur, ASP_TICK );
  else if( track )
    take_end( c, c->cur );

  lap( c, "take", &t0 );

    /* the loop goes out ahead of the recording by the round trip, so what is played against it lands back in place */
    {
    int64_t outpos = ( recpos + c->latency ) % c->size, mix[2 * ASP_TICK];
    c->outpos = outpos;
    if( outpos < ASP_TICK )
      {
      ++c->pass;
      logf_( c, "wrap", "{\"iter\":%llu,\"pass\":%lld}", (unsigned long long)c->iter, (long long)c->pass );
      }
    lap( c, "wrap", &t0 );
      {
      uint64_t look = win_look( c, rel * ASP_TICK );
      if( look > c->peak )
        c->peak = look;
      } /* clip: the gain comes down over this tick, before the loud chip is played */
    win_play( c, rel * ASP_TICK, mix );
    c->peak = asp_mix_out( c->peak, out, ASP_TICK, mix, &c->out_shift );
    win_stamp( c, rel * ASP_TICK );
    lap( c, "tank", &t0 );
    }
  memcpy( c->prev, c->cur, sizeof c->prev );
  c->have_prev = 1;
  c->load = ( now_ms() - c->t_tick ) / ( ASP_TICK * 1000.0 / RATE ) * 100;
  if( c->load > c->load_max )
    c->load_max = c->load;
  }

/* the rms of one channel of a tick, in dB, for the meters */
static double rms_db( const int32_t *p, int ch )
  {
  double s = 0;
  for( int i = 0; i < ASP_TICK; i++ )
    {
    double v = p[2 * i + ch];
    s += v * v;
    }
  return s > 0 ? 10 * log10( s / ASP_TICK / 4.611686018427388e18 ) : -200;
  }

/* draining before the round trip is known (or while it is hunted again): moves are only done in play, and nobody is
   listening any more, so the hunt is over. play goes on from the top of the loop at the last round trip known, and
   nothing is recorded */
static void drain_play( AspCore *c )
  {
  win_flush( c );
  c->phase = 1;
  c->origin = c->tick;
  c->live = 0;
  c->have_prev = 0;
  c->hush = INT64_MAX;
  logf_( c, "sync_dropped", "{\"moves\":%d}", c->nmv );
  }

/* one tick: ASP_TICK frames in, ASP_TICK frames out */
int asp_core_tick( AspCore *c, const int32_t *in, int32_t *out )
  {
  if( c->phase == 0 && c->drain && c->nmv )
    drain_play( c );
  if( c->phase == 0 )
    sync_tick( c, in, out );
  else
    play_tick( c, in, out );
  for( int ch = 0; ch < 2; ch++ )
    {
    c->m_in[ch] = rms_db( in, ch );
    c->m_out[ch] = rms_db( out, ch );
    }
  c->tick++;
  return 0;
  }

/* --- control --- */

/* safe mode on or off: while on, nothing is recorded */
void asp_core_safe( AspCore *c, int on )
  {
  asp_gate_event_share( c->gate, 1 );
  if( on == ! c->live )
    return;
  c->live = ! on;
  if( on && c->enc )
    take_end( c, NULL );
  logf_( c, on ? "safe_on" : "safe_off", "{}" );
  }

/* drop the alignment and hunt for the round trip again */
void asp_core_resync( AspCore *c )
  {
  if( c->enc )
    {
    c->t_damaged = 1;
    take_end( c, NULL );
    }
  logf_( c, "resync", "{}" );
  sync_begin( c );
  }

/* the sound card starved or dropped frames */
void asp_core_edge( AspCore *c, int starve, int64_t frames )
  {
  logf_( c, starve ? "edge_starve" : "edge_drop", "{\"frames\":%lld}", (long long)frames );
  if( c->phase == 1 ) /* the alignment is gone: no take is trusted, hunt again */
    {
    if( c->enc )
      {
      c->t_damaged = 1;
      take_end( c, NULL );
      }
    sync_begin( c );
    }
  }

/* set the gate and ring margins */
void asp_core_gate( AspCore *c, double gate_db, double ring_db )
  {
  asp_gate_set( c->gate, gate_db, ring_db );
  logf_( c, "gate_set", "{\"gate\":%.1f,\"ring\":%.1f}", asp_gate_margin( c->gate ), asp_gate_ring( c->gate ) );
  }

/* set the low cut and strictness; a negative value leaves that one as it is */
void asp_core_gate_options( AspCore *c, double lowcut, int strict )
  {
  if( lowcut >= 0 )
    asp_gate_set_lowcut( c->gate, lowcut );
  if( strict >= 0 )
    asp_gate_set_strict( c->gate, strict );
  logf_( c, "gate_set", "{\"lowcut\":%.0f,\"strict\":%d}", asp_gate_lowcut( c->gate ), asp_gate_strict( c->gate ) );
  }

/* have the gate learn the room again, once no take is open */
void asp_core_gate_relearn( AspCore *c )
  {
  c->gate_relearn = 1;
  }

/* a snapshot of the core for the shells */
void asp_core_status( const AspCore *c, AspCoreStatus *st )
  {
  int in = 0;
  for( int i = 0; i < c->nlt; i++ )
    in += c->lt[i].in;

  st->phase = c->phase;
  st->tick = c->tick;
  st->origin = c->origin;
  st->latency = c->latency;
  st->hush = c->hush;
  st->iter = c->iter;
  st->live = c->live;
  st->take_open = c->enc != NULL;
  for( int ch = 0; ch < 2; ch++ )
    {
    st->in_db[ch] = c->m_in[ch];
    st->out_db[ch] = c->m_out[ch];
    }
  st->take_iter = c->t_iter;
  st->take_off = c->t_off;
  st->take_frames = c->t_frames;

  st->load = c->load;
  st->gain_shift = c->out_shift;
  st->sync_shift = c->sync ? asp_sync_level( c->sync ) : 0;
  st->loop_takes = in;
  st->jobs = c->nmv;
  st->automix = c->cfg.automix;
  st->input = c->cfg.input;
  st->lowcut = asp_gate_lowcut( c->gate );
  st->strict = asp_gate_strict( c->gate );
  st->gate_db = asp_gate_margin( c->gate );
  st->ring_db = asp_gate_ring( c->gate );
  st->gate_learnt = asp_gate_learnt( c->gate );

  st->log_seq = asp_log_last( c->store );
  st->loop_frames = c->size;
  st->peak = (int64_t)c->peak;
  }

/* revert the store to log point seq (safe mode only) and queue the moves that bring the loop along */
int64_t asp_core_revert( AspCore *c, int64_t seq )
  {
  if( c->live )
    return -1;
  if( c->enc )
    take_end( c, NULL );

  int64_t r = asp_revert( c->store, seq, "aspace" );
  if( r < 0 )
    return -1;

  /* queued and running moves are left alone. the tank follows by moves, never by a rebuild: every take whose place
     differs between what it is going to (in memory) and the reverted state gets a move from the one to the other,
     and a take that is not in the reverted state goes out */
  LoopTake *old = c->lt;
  int nold = c->nlt;
  c->lt = NULL;
  c->nlt = c->caplt = 0;
  Load ld = { c };
  asp_fold( c->store, -1, load_cb, &ld );

  for( int i = 0; i < nold; i++ )
    {
    const LoopTake *o = old + i;
    LoopTake *n = NULL;
    char st[300] = "";
    for( int k = 0; k < c->nlt; k++ )
      if( c->lt[k].id == o->id )
        n = c->lt + k;
    if( n )
      state_json( n, n->in ? "mix" : "off", st, sizeof st );
    AspPlace to = n ? n->now : o->now;
    int in = n ? n->in : 0;
    if( ( o->in != in || ( in && ! asp_place_eq( o->now, to ) ) ) && c->cfg.feed )
      queue_move( c, (LoopTake *)( n ? n : o ), o->now, to, o->in, in, st );
    }

  free( old );
  logf_( c, "reverted", "{\"to\":%lld,\"seq\":%lld,\"takes\":%d}", (long long)seq, (long long)r, c->nlt );
  return r;
  }

/* end the open take, flush the window and free the core; unfinished moves stay listed */
int asp_core_close( AspCore *c )
  {
  if( c->enc )
    take_end( c, NULL );

  win_flush( c ); /* what the head has entered goes to the tank; moves that finish are done */
  if( c->nmv )
    logf_( c, "moves_left", "{\"n\":%d}", c->nmv );
  while( c->nmv )
    mv_drop( c, c->nmv - 1 ); /* the store's list of moves says where they were: the next open goes on */

  logf_( c, "core_close", "{}" );

  asp_gate_free( c->gate );
  asp_sync_free( c->sync );
  free( c->lt );
  free( c->mv );
  free( c->win );
  asp_pk_free( &c->pk );
  free( c );
  return 0;
  }
