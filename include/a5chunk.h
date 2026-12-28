/* a5chunk: one tick of sound <-> the bytes that are sent. fewer bits are sent by clearing the low ones (shifts and
   masks only) and letting the codec find that they are empty. bits are counted down from the tick's own peak, so
   quiet playing keeps its detail. no sockets, no clocks */
#ifndef A5CHUNK_H
#define A5CHUNK_H
#include <stddef.h>
#include <stdint.h>
#include "a5tick.h"

#define A5CHUNK_CH 2
#define A5CHUNK_MIN 8 /* the fewest bits ever sent */
#define A5CHUNK_MAX 32
#define A5CHUNK_BYTES ( ASP_TICK * A5CHUNK_CH * 4 + 4096 ) /* no coded tick is longer */

typedef struct A5Chunk A5Chunk;

/* the coder. NULL if there is no memory */
A5Chunk *a5chunk_new( void );

/* free it */
void a5chunk_free( A5Chunk *c );

/* how many low bits to clear so that `depth` are left under the tick's peak, and none below `floor` bits of full
   scale (32: no floor) */
int a5chunk_shift( const int32_t *pcm, int depth, int floor );

/* code a tick with its low `shift` bits cleared. out holds A5CHUNK_BYTES. returns the length, 0 if it failed; *crc is
   of the sound as the listener must get it */
size_t a5chunk_code( A5Chunk *c, const int32_t *pcm, int shift, unsigned char *out, uint32_t *crc );

/* decode a tick. 0 ok; -1 damaged, and then pcm is silence */
int a5chunk_decode( const unsigned char *p, size_t n, uint32_t crc, int32_t *pcm );
#endif
