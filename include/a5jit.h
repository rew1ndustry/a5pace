/* a5jit: the listener's buffer. ticks arrive in pieces, in any order, twice or never; one tick goes out for every
   tick asked for, always. a tick that is not whole in time goes out as silence of exactly its length, so what comes
   after it is still in its right place. sound is never stretched, and moves only by whole ticks, when it must, and
   says so. no sockets, no clocks of its own */
#ifndef A5JIT_H
#define A5JIT_H
#include <stddef.h>
#include <stdint.h>

#define A5JIT_PIECE 1150 /* bytes of a coded tick in one packet */
#define A5JIT_PIECES 80 /* the most pieces */
#define A5JIT_RING 128 /* ticks held */

typedef enum
  {
  A5J_WAIT, /* no stream yet, or it has ended: silence */
  A5J_PLAY, /* a whole tick */
  A5J_GAP, /* this tick did not come in time: silence in its place */
  A5J_HOLD /* the stream runs late: silence put in, to let it get ahead */
  } A5JitWhat;

typedef struct
  {
  uint32_t tick, crc;
  int len, pieces;
  } A5JitHead;

typedef struct
  {
  uint32_t tick;
  unsigned char bits[A5JIT_PIECES / 8]; /* pieces wanted */
  } A5JitWant;

typedef struct
  {
  int64_t out, played, gaps, waits, holds, skips; /* ticks. out is the sum of played, gaps, waits and holds */
  int64_t shifts; /* times the stream was moved, by holds or skips */
  int64_t late; /* ticks whose first sending came too late */
  } A5JitCount;

typedef struct A5Jit A5Jit;

/* make one */
A5Jit *a5jit_new( void );

/* free it */
void a5jit_free( A5Jit *j );

/* a new stream begins with this tick, to be heard `buffer` ticks from now */
void a5jit_start( A5Jit *j, uint32_t tick, int buffer );

/* the buffer may grow to this many ticks by itself: when a tick is not there in time, the stream waits for it a little instead of
   leaving it out. each time it moves by whole ticks. 0, as it starts: never, the sound keeps its place */
void a5jit_most( A5Jit *j, int most );

/* a piece. again: it had been asked for. 1 it was wanted, 0 not (late, or here already), -1 it makes no sense */
int a5jit_put( A5Jit *j, const A5JitHead *h, int piece, int again, const unsigned char *p, int n );

/* the stream has this many ticks and no more */
void a5jit_end( A5Jit *j, uint32_t ticks );

/* the tick that is due now. out (A5JIT_PIECE * A5JIT_PIECES bytes) and *h are filled in for A5J_PLAY; *h has the
   tick's number for A5J_GAP too */
A5JitWhat a5jit_due( A5Jit *j, A5JitHead *h, unsigned char *out );

/* pieces to ask for: missing for `settle` ms, and not asked for in the last `again` ms */
int a5jit_wants( A5Jit *j, int64_t now, int settle, int again, A5JitWant *w, int most );

/* the tick that would be due now if none were being held back (it can be below 0), how many ticks are held ahead of it, and what has gone out */
int32_t a5jit_next( const A5Jit *j );
int a5jit_ahead( const A5Jit *j );
int a5jit_buffer( const A5Jit *j );
A5JitCount a5jit_count( const A5Jit *j );
#endif
