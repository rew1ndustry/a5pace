/* a5say: what the sender puts in the next packet of live sound: which blocks, and with how many bits. the choice is
   made anew for every packet, from the speed of the line, what still waits, and the time there is. no sockets, no
   clocks: time is an argument */
#ifndef A5SAY_H
#define A5SAY_H
#include <stddef.h>
#include <stdint.h>
#include "a5pack.h"

#define A5SAY_TICK 60 /* blocks in a tick */
#define A5SAY_LEAST 8 /* the fewest bits ever sent */

typedef struct
  {
  uint32_t first;
  int n, shift, again;
  size_t len;
  unsigned char data[A5PACK_ROOM];
  } A5SayPacket;

typedef struct
  {
  int64_t rate; /* bytes a second that live sound may use */
  int next; /* the tick the listener hears now; A5SAY_ANY if it has not begun */
  int margin; /* ms a block needs to get there */
  int most; /* no more bits than this under the peak */
  int floor; /* and none below this many bits of full scale (32: no floor) */
  int over; /* bytes a packet takes besides its sound */
  } A5SayLine;

#define A5SAY_ANY ( -0x40000000 )

typedef struct A5Say A5Say;

/* make one; free it */
A5Say *a5say_new( void );
void a5say_free( A5Say *s );

/* a tick from the source, which came now. the next is expected a tick later */
void a5say_tick( A5Say *s, const int32_t *pcm, int64_t now );

/* the listener misses these. blocks no longer kept are passed over */
void a5say_again( A5Say *s, uint32_t first, int n );

/* forget what waits: nobody is listening */
void a5say_empty( A5Say *s );

/* the next packet: what was asked for again first. 1 if there is one, 0 if nothing waits that can be there in time */
int a5say_next( A5Say *s, int64_t now, const A5SayLine *l, A5SayPacket *p );

/* blocks so far; blocks that wait; blocks left out because they could not be there in time; the bits of the last
   packet */
uint32_t a5say_blocks( const A5Say *s );
int a5say_waiting( const A5Say *s );
int64_t a5say_left_out( const A5Say *s );
int a5say_depth( const A5Say *s );
#endif
