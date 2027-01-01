/* a5pack: blocks of sound <-> what one packet carries. a packet never needs another one to be understood. two kinds:

     sound   1 to A5K_MOST blocks with their low `shift` bits cleared, coded together by the codec
     low     the bits from - 1 down to `to` of some blocks, packed side by side as they are: they do not compress

   shifts and masks only. no sockets, no clocks. blocks and levels are those of a5keep.h */
#ifndef A5PACK_H
#define A5PACK_H
#include <stddef.h>
#include <stdint.h>
#include "a5keep.h"

#define A5PACK_ROOM 1320 /* one block always fits in this, whatever the sound */
#define A5PACK_LOW( blocks, bits )                                                                                     \
  ( (size_t)( blocks ) * ( bits ) * ( A5K_BLOCK * A5K_CH / 8 ) ) /* bytes of low bits */

/* how many low bits to clear in n blocks so that `depth` are left under their peak, and none below `floor` bits of
   full scale (32: no floor) */
int a5pack_shift( const int32_t *pcm, int n, int depth, int floor );

/* as many blocks as fit in A5PACK_ROOM bytes, from the n given, each with its low `shift` bits cleared. returns the
   length, 0 if the codec failed; *took is how many blocks went in, at least 1 */
size_t a5pack_sound( const int32_t *pcm, int n, int shift, unsigned char *out, int *took );

/* the n blocks back. 0 ok; -1 damaged, or not that many, and then pcm is silence */
int a5pack_sound_open( const unsigned char *p, size_t len, int n, int32_t *pcm );

/* bits from - 1 down to `to` of n blocks. 0 <= to < from <= 31. out has room for A5PACK_LOW( n, from - to ), which is
   returned */
size_t a5pack_low( const int32_t *pcm, int n, int from, int to, unsigned char *out );

/* those bits in their places, all others 0, as a5keep_low wants them. 0 ok; -1 if the length does not fit */
int a5pack_low_open( const unsigned char *p, size_t len, int n, int from, int to, int32_t *pcm );
#endif
