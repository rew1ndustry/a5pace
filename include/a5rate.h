/* a5rate: the throttle. how fast to send to one listener, and so how many bits of each tick. it learns from what the
   listener says has arrived: when packets are held up on the way or lost, it sends less at once; when all is well, it
   tries a little more. time is an argument, so tests can play any line they like. whole numbers only */
#ifndef A5RATE_H
#define A5RATE_H
#include <stddef.h>
#include <stdint.h>

typedef struct
  {
  int64_t rate, most; /* bytes a second: now, and never more than */
  int64_t before; /* the speed when it was last cut */
  int64_t arrived; /* bytes a second the listener got, smoothed */
  int depth; /* bits in the last tick sent */
  int held; /* ms packets are held up on the way, more than the least seen */
  int lost; /* packets lost, per thousand */
  int usual;                /* loss that is the line's own: it stayed when less was sent. per thousand */
  int tried;                /* the loss that made it send less, until it is known whether that helped */
  int cuts; /* times it has sent less */
  int64_t calm; /* no change before this time */
  int64_t at; /* the last look, and the counts then */
  uint32_t high, count, bytes;
  int started;
  int32_t least, least_now; /* the shortest way, relative: the last two stretches of time */
  int64_t stretch;
  } A5Rate;

/* what one tick would take at a depth, in bytes. a5rate_depth asks as few times as it can */
typedef size_t ( *A5RateSize )( void *user, int depth );

/* start, at kbit/s, never above most (0: no limit but 50 Mbit/s) */
void a5rate_start( A5Rate *r, int64_t now, int kbit, int most_kbit );

/* change the limit while running */
void a5rate_most( A5Rate *r, int most_kbit );

/* the listener's report. high: the highest packet number it has seen; count and bytes: all it ever got; way: its
   clock less ours for the quickest packet since its last report, in ms */
void a5rate_report( A5Rate *r, int64_t now, uint32_t high, uint32_t count, uint32_t bytes, int32_t way );

/* the listener has been away: forget what was measured on the old way, and keep the speed */
void a5rate_again( A5Rate *r, int64_t now );

/* the depth for the next tick, which must be there in `left` ms, with `waiting` bytes still to go out: down at once as far as it must, up one bit at a
   time. 0: there is no room even for the fewest bits, so leave this tick out */
int a5rate_depth( A5Rate *r, size_t waiting, int left, A5RateSize size, void *user );
#endif
