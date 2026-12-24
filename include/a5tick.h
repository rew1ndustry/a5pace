/* a5tick: what happens to the sound of the loop in one tick, and nothing else. it holds the window of chips in memory, adds takes
   to it, and makes the output: shifts, adds, the peak and the output's fade. whole numbers only: no files, no store, no clock, no
   allocation, no floating point. it is the part that could move to an FPGA (docs/POLISH-PLAN.md).

   the host (aspcore.c) owns the takes, the moves, the log and the commands, reads and writes the chips, and gives this the memory
   it works in. in a tick, in this order:

     a5tick_begin                    where the record head is now
     a5tick_out until NULL           the host writes each of these chips to the loop file
     a5tick_in until NULL            the host fills each of these from the loop file
     a5tick_enter                    the chips the record head enters take the iteration
     a5tick_add, as often as needed  lists of at most A5T_ADDS adds: the moves and the live feed, in any order
     a5tick_play                     one tick of output

   frames are counted from the tick the loop began, and a chip is lap * chips + k: a lap is a run of chips, and the window never
   takes one lap for the next (the loop must be longer than the window: a5tick_fits) */
#ifndef A5TICK_H
#define A5TICK_H
#include <stdint.h>

#define ASP_TICK 9600 /* frames in a tick: 1/5 s at 48 kHz */
#define ASP_LEV_OFF 99 /* the channel is not in the loop */
#define ASP_LEV_MIN ( -8 )
#define ASP_LEV_MAX 31

/* the most adds in one list. more than this in a tick are given in several lists */
#define A5T_ADDS 8

/* how a take is heard: for the left and the right output, the channel of the take it comes from, and its level, a right shift
   (0 as recorded, 1 half, -1 double) or ASP_LEV_OFF */
typedef struct
  {
  int src[2], lev[2];
  } A5View;

/* n frames of a take (ch channels, interleaved) to go into the loop from frame `at`: taken away as they were heard (from), and put
   in as they are to be heard (to). insert, remove and a change of level are one operation, and exact. it may span chips */
typedef struct
  {
  int64_t at, n;
  const int32_t *pcm;
  int ch;
  A5View from, to;
  } A5Add;

/* a chip in the window: chip a (lap * chips + k). iter, out_shift and flags are what its header on disk says of the same name */
typedef struct
  {
  int64_t a;
  uint64_t iter;
  int32_t out_shift;
  uint32_t flags;
  int64_t mix[2 * ASP_TICK];
  } A5Chip;

/* one loop being played. the host may read all of it, and may set peak */
typedef struct
  {
  int64_t size, chips, latency; /* the loop in frames and in chips; the output is latency ahead of the record head */
  A5Chip *win; /* the host's memory: room for cap chips */
  int cap, on;
  int64_t first, end; /* the window holds chips first to end - 1 */
  int64_t enter; /* the next chip the record head has not entered */
  int64_t P; /* this tick's record start, in frames */
  uint64_t peak; /* the loudest the loop has been, peak to peak: it sets the output's shift */
  int out_shift; /* how far the last output tick was brought down to fit */
  int64_t mix[2 * ASP_TICK]; /* the tick being played */
  } A5Tick;

// a loop of this many frames, with an empty window
void a5tick_init( A5Tick *t, int64_t size, uint64_t peak );

// 1 if the loop is longer than the window this latency needs
int a5tick_fits( int64_t size, int64_t latency );

// how many chips of room the window needs
int a5tick_room( int64_t latency );

// start the window, empty, with the record head at frame P. win is the host's, and stays so
void a5tick_open( A5Tick *t, A5Chip *win, int cap, int64_t latency, int64_t P );

// a new tick: the record head is at frame P
void a5tick_begin( A5Tick *t, int64_t P );

// the next chip the record head has left for good, to be written; NULL when there is none. good until a5tick_in
A5Chip *a5tick_out( A5Tick *t );

// the next chip the coming output needs, to be filled by the host; NULL when there is none. a is set already
A5Chip *a5tick_in( A5Tick *t );

// the next chip of the whole window, to be written; NULL when there is none, and the window is then closed
A5Chip *a5tick_flush( A5Tick *t );

// the chips the record head enters in this tick belong to iteration iter
void a5tick_enter( A5Tick *t, uint64_t iter );

/* do a list of adds, in any order: the sum is the same. 0, or -1 if one of them lay partly outside the window (what lay before the
   gap is added) */
int a5tick_add( A5Tick *t, const A5Add *list, int n );

// one tick of output (2 * ASP_TICK samples), brought down to fit, and marked on the chips it came from
void a5tick_play( A5Tick *t, int32_t *out );

// chip a, if the window holds it, else NULL
A5Chip *a5tick_chip( A5Tick *t, int64_t a );

// the first and the last chip the output of this tick touches
int64_t a5tick_playing( const A5Tick *t );
int64_t a5tick_front( const A5Tick *t );

// the first frame of chip a; its number in the loop file; its lap
int64_t a5tick_start( const A5Tick *t, int64_t a );
int64_t a5tick_number( const A5Tick *t, int64_t a );
int64_t a5tick_lap( const A5Tick *t, int64_t a );

/* the frame for position p of the loop (it may be past the end) near the record head: from a tick behind it (a pre-roll) to
   nearly a lap ahead */
int64_t a5tick_near( const A5Tick *t, int64_t p );

/* --- the arithmetic, also used on loops that are not being played --- */

// a sample at a level: a shift, right is quieter, left is louder
int64_t asp_level( int64_t x, int lev );

// frames skip to skip + n - 1 of an add go into mix (its place is not looked at)
void asp_mix_add( const A5Add *d, int64_t skip, int64_t n, int64_t *mix );

/* n frames of the loop to output samples; returns the new peak (peak to peak).
   shift: how far the last call was brought down to fit (kept between calls). when it changes, these frames fade from
   the old scale to the new one, so the change is never a step. */
uint64_t asp_mix_out( uint64_t peak, int32_t *pcm, int64_t n, const int64_t *mix, int *shift );
#endif
