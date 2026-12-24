/* aspcore: the tick loop. a pure function over buffers: asp_core_tick takes one tick of input
   (ASP_TICK stereo frames of int32) and returns one tick of output. no devices, no clocks, no
   threads; the edge (aspface, an adapter, a file reader) calls it once per tick, in lockstep.
     phase SYNC  plays the sync tone and hunts the round trip (sync.h)
     phase PLAY  plays the loop ahead by the latency, gates the input, records takes into the
                 store (streamed to flac) and feeds them into the tank as they arrive
   everything that happens is logged to the store. see docs/EDGE.md and docs/DATA.md */
#ifndef ASPCORE_H
#define ASPCORE_H
#include "aspstore.h"
#include "asptank.h"
#include "sync.h"

typedef struct AspCore AspCore;

/* automix: what happens to takes as the loop runs. one at a time. */
enum { ASP_AUTOMIX_OFF = 0,        /* plain loop: every take goes into the loop (the default) */
       ASP_AUTOMIX_OVERLAP,    /* a take goes out of the loop when n newer takes have overlapped it */
       ASP_AUTOMIX_SWAP,       /* successive takes swap channels (mono takes: hard left, hard right) */
       ASP_AUTOMIX_KEEP };     /* record and store the takes, but do not put them into the loop */
typedef struct { int mode, n, each; } AspAutomix;   /* each: SWAP also within an iteration */

typedef struct
  {
  AspSyncCfg sync;
  double gate_db, ring_db;     /* gate margin, ring rule; 0 keeps the defaults (18, 7.5) */
  double lowcut;               /* Hz: the instrument's lowest note; nothing below opens the gate. 0 or 30: as asp4 */
  int    strict;               /* 1: one band alone over its threshold no longer opens the gate */
  double minpeak;              /* dBFS (negative), 0 = off: a take that never reaches this is not kept */
  int    input;                /* which input channels are used: 0 auto (decide from what rings), 1 left, 2 right (mono, from the start),
                                  3 stereo (both, never mono). fixed settings record mono and put it in the middle at once */
  int    live;                 /* record takes (default 1); 0 starts safe */
  int    feed;                 /* put each take into the loop as it is recorded (default 1) */
  int    mono_detect;          /* record a take from one channel (or two identical ones) as mono (default 1) */
  int    mono_lev;             /* where a mono take sits: level shift on both channels, a right shift in bits (default 0) */
  AspAutomix automix;
  double budget;               /* fraction of a tick (0 = 0.8) after which no level move that has not begun is started; one that has begun always finishes */
  int64_t declared_latency;    /* frames, > 0: the round trip is declared, not measured; no sync tone, play from the first tick */
  } AspCoreCfg;

typedef struct
  {
  int      phase;              /* 0 sync, 1 play */
  int64_t  tick, origin, latency, hush;
  uint64_t iter;
  int      live, take_open;
  int64_t  take_iter, take_off, take_frames;
  double   in_db[2], out_db[2];     /* rms of the last tick, left and right, dB against full scale (-200 for silence): what came in, what went out */
  int      sync_shift;
  int      loop_takes, jobs;     /* takes in the loop; level moves still being made */
  AspAutomix automix;
  double   gate_db, ring_db, lowcut; int gate_learnt, strict, input;
  int64_t  log_seq, loop_frames, peak;
  double   load;                    /* time the last tick took, in percent of a tick (over 100: the tick overran) */
  int      gain_shift;              /* how far the last output tick was brought down to fit (bits) */
  } AspCoreStatus;

void     asp_core_defaults( AspCoreCfg *c );
AspCore *asp_core_open( AspStore *s, AspTank *t, const AspCoreCfg *c, char *err, int errn );
int      asp_core_close( AspCore *c );             /* ends a take in progress; moves not finished stay listed in the store, and the next open goes on with them */
int      asp_core_tick( AspCore *c, const int32_t *in, int32_t *out );
void     asp_core_status( const AspCore *c, AspCoreStatus *st );

/* control events, all logged */
void     asp_core_safe( AspCore *c, int on );      /* SAFE: no takes are recorded; an open one is ended */
void     asp_core_resync( AspCore *c );            /* SYNC: hunt the round trip again */
void     asp_core_edge( AspCore *c, int starve, int64_t frames );   /* the edge dropped or starved samples */
void     asp_core_gate( AspCore *c, double gate_db, double ring_db );
/* go back to how things were at a log point: only while safe. appends a revert event and queues a move for
   each take that differs; the loop is never rebuilt, and moves already queued are left alone. returns the revert's seq,
   -1 if not safe */
int64_t  asp_core_revert( AspCore *c, int64_t seq );
/* a setup: the gate, ring, lowcut, strict, mono and automix keys of a settings text (settings.h), applied now and kept in
   the store as the state of take 0 (so a revert restores them). profile is the name it came from, for the list */
void     asp_core_settings( AspCore *c, const char *profile, const char *text );
const char *asp_core_profile( const AspCore *c );
const char *asp_core_settings_text( const AspCore *c );
/* take the recorded takes out of the loop (they stay in the store, and a revert can bring them back); all also takes out
   generated ones (the clicks, an imported file). returns how many */
int      asp_core_wipe( AspCore *c, int all );
void     asp_core_automix( AspCore *c, int mode, int n, int each );
void     asp_core_gate_options( AspCore *c, double lowcut, int strict );   /* lowcut < 0 keeps it; strict < 0 keeps it */
/* the mix of takes, by hand. iter and off pick a take; off < 0 is every take that starts in that iteration.
   gain (a bit shift, + louder) and pan (a bit shift, + right) are absolute: set again, they replace, never add. a value not given
   is left as the take has it. act mutes (out of the loop, whatever its mix), plays (back in at its mix) or toggles.
   now: do it at once; otherwise a take is changed behind the head, and the change is heard from its next start.
   returns how many takes matched. a take given a gain or pan is not touched by the automix again. */
enum { ASP_MIX_NONE = 0, ASP_MIX_MUTE, ASP_MIX_PLAY, ASP_MIX_TOGGLE };
typedef struct { int set_gain, gsh, set_pan, pan, act, now; } AspMixCmd;   /* set_*: 1 to the value, 2 keep the take's own value but as an explicit mix */
int      asp_core_mix( AspCore *c, int64_t iter, int64_t off, const AspMixCmd *m );
typedef struct { int64_t id, iter, off, len; int in, mono, mixed, gsh, pan, pending; } AspCoreTake;   /* pending: 1 waits for the take's next start, 2 at once */
int      asp_core_takes( const AspCore *c, void (*cb)( void *, const AspCoreTake * ), void *u );
/* the same with the levels of each take, a byte a tick (asppeaks.h), for the takes that start in iterations from..to. the take
   being recorded comes last with open set; its levels grow as it goes */
typedef void (*AspMapCb)( void *u, const AspCoreTake *t, int open, const uint8_t *pk, int n );
int      asp_core_map( const AspCore *c, int64_t from, int64_t to, AspMapCb cb, void *u );
/* the takes of the n highest iterations above `above` that have any (the generated 90000 series included), lowest iteration first;
   the shell pins them under the map */
int      asp_core_map_high( const AspCore *c, int64_t above, int n, AspMapCb cb, void *u );
int      asp_core_pending( const AspCore *c, int64_t id );
/* closing: every queued move now runs as if it were NOW (it keeps its place in the order, nothing is dropped); keep calling
   asp_core_tick until asp_core_moves is 0, then close */
void     asp_core_drain( AspCore *c );
/* GAINRESET: forget the loop peak, the output gain comes back up to what the chips ahead need (slope over one tick) */
void     asp_core_gainreset( AspCore *c );
int      asp_core_moves( const AspCore *c );                       /* moves still queued */
/* the tank file whole: what the window holds of the loop goes to it (the window is read again on the next tick). for tests and tools that read the tank while the core runs; the core itself never needs it */
void     asp_core_flush( AspCore *c );
/* generated tracks for a space that is running (a5click, a5import). part is the file name under tmp/; kind "click" (the
   loop long, mono) or "file". *iter <= 0 picks the next free iteration in the 90000 series */
int64_t  asp_core_gen_add( AspCore *c, int64_t *iter, const char *part, const char *kind, const char *style, int ll, int lr, int in );
int      asp_core_click_clear( AspCore *c );
/* undo, as mix changes (no rebuild, no safe mode): the last recorded take goes out of the loop (or all the takes of its
   iteration) and the takes automix took out because of it come back. now: heard at once, else from the next start.
   returns how many went out, -1 for nothing to undo */
int      asp_core_undo( AspCore *c, int whole_iter, int now );
int      asp_core_toggle_last( AspCore *c, int now );        /* mix or mute the most recent recorded take (keep mode) */
int      asp_core_restore( AspCore *c, int64_t seq, int now );   /* the mix as it was at that log point; returns how many takes changed */
void     asp_core_gate_relearn( AspCore *c );      /* learn the floor again, once no take is open */
#endif
