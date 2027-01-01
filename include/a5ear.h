/* a5ear: the listener's buffer for sound that comes in blocks. one tick goes out for every tick asked for, always. a
   block that is not there in time is silence of exactly its length, and all others are in their right places. sound is
   never stretched. it moves only by whole ticks, when it must, and says so. no sockets, no clocks of its own */
#ifndef A5EAR_H
#define A5EAR_H
#include <stdint.h>
#include "a5keep.h"

#define A5EAR_TICK 60 /* blocks in a tick */

typedef enum
  {
  A5E_WAIT, /* no stream yet, or it has ended: silence */
  A5E_PLAY, /* a tick, whole or with some blocks of silence */
  A5E_GAP, /* nothing of this tick came in time: silence in its place */
  A5E_HOLD /* the stream runs late: silence put in, to let it get ahead */
  } A5EarWhat;

typedef struct
  {
  int64_t out, played, gaps, waits, holds, skips; /* ticks. out is the sum of played, gaps, waits and holds */
  int64_t missing; /* blocks of silence inside played ticks */
  int64_t shifts; /* times the stream was moved, by holds or skips */
  int64_t late; /* ticks of which something came too late at its first sending */
  } A5EarCount;

typedef struct
  {
  uint32_t first;
  int n;
  } A5EarSpan;

typedef struct A5Ear A5Ear;

/* make one; free it */
A5Ear *a5ear_new( void );
void a5ear_free( A5Ear *e );

/* a new stream begins with the tick of this block, or the next if it is not that tick's first. it is heard `buffer`
   ticks from now, and the buffer may grow to `most` by itself */
void a5ear_start( A5Ear *e, uint32_t block, int buffer, int most );

/* n blocks whose low `level` bits are missing. again: they had been asked for. a better block replaces a worse one */
void a5ear_put( A5Ear *e, uint32_t first, int n, int level, int again, const int32_t *pcm );

/* the stream has this many blocks and no more */
void a5ear_end( A5Ear *e, uint32_t blocks );

/* the tick that is due now, into pcm. *tick: its number, for A5E_PLAY and A5E_GAP. *missing: its silent blocks */
A5EarWhat a5ear_due( A5Ear *e, int32_t *pcm, uint32_t *tick, int *missing );

/* blocks to ask for: missing for `settle` ms, and not asked for in the last `again` ms */
int a5ear_wants( A5Ear *e, int64_t now, int settle, int again, A5EarSpan *w, int most );

/* the tick that would be due now if none were being held back (it can be below 0), the ticks held ahead of it, how long
   the buffer is, and what has gone out */
int32_t a5ear_next( const A5Ear *e );
int a5ear_ahead( const A5Ear *e );
int a5ear_buffer( const A5Ear *e );
A5EarCount a5ear_count( const A5Ear *e );
#endif
