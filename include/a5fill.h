/* a5fill: everything a two-way a5tream does with its store (a5keep). it keeps one's own sound whole, keeps the other
   side's as it came, asks for what is missing there, and answers the other side's asking. no sockets: bodies of
   packets go in and out.

   the side that lacks something decides. it asks for one batch at a time: spans of blocks of one run, each with the
   level it holds them at. the other side sends the missing bits, and then says the batch is done. what was lost on
   the way is simply still missing, and comes in a later batch.

   two threads of its own read the store. the calls below never wait for the disk, except open and close. they are all
   for one thread, the network's. numbers in a body are little endian:

     RUNS   who (16), flags: 1 my input has ended, 2 I have all of yours and it has ended,
            4 I have all of your older runs; blocks of this run so far (4); all my older
            runs (2); n (1), and for each: run (8), blocks (4); then the block of your run of now up to which I have it
            whole (4). the older runs are told a few at a time
     WANT   batch (4), run (8), n (1), and for each: first (4), blocks (2), the level held (1)
     DONE   batch (4), n (1), and for each: first (4), blocks (2): these I do not have myself
     FILL   the head below, run (8), and blocks at all 32 bits, coded
     LOW    the head below, run (8), a crc for each block (4), and their low bits

   the head of FILL and LOW, as of SOUND, is A5F_HEAD bytes: type, level, blocks (1 each), flags (1), first (4), and
   16 bytes that belong to the network. for LOW the level is the one the blocks were held at */
#ifndef A5FILL_H
#define A5FILL_H
#include <stddef.h>
#include <stdint.h>
#include "a5keep.h"

#define A5F_HEAD 24
#define A5F_BODY 1364 /* the longest body */

typedef struct A5Fill A5Fill;

typedef struct
  {
  int runs, known; /* the other side's runs: how many it has, and how many we know of */
  int64_t blocks, whole, part, none; /* of the other side's sound, in all its runs */
  int full; /* 1: nothing of what the other side has is missing here */
  int64_t asked, sent; /* batches asked for, and packets of filling in made for the other side */
  A5KeepFault fault;
  } A5FillCount;

/* open the store in dir, for the run with this id. NULL and errno if that fails. runs of one's own that were cut off
   are closed */
A5Fill *a5fill_open( const char *dir, const unsigned char run[8] );

/* close one's own run and the store. waits for the disk */
void a5fill_close( A5Fill *f );

/* blocks of one's own, whole; and no more will come */
int a5fill_mine( A5Fill *f, uint32_t first, int n, const int32_t *pcm );
void a5fill_ended( A5Fill *f );

/* live blocks of the other side's run, as they came */
void a5fill_heard( A5Fill *f, const unsigned char run[8], uint32_t first, int n, int level, const int32_t *pcm );

/* with whom we are, by its run; and blocks before this one are no longer waited for in live sound */
void a5fill_with( A5Fill *f, const unsigned char run[8] );
void a5fill_past( A5Fill *f, int64_t block );

/* a body of type RUNS, WANT, DONE, FILL or LOW from the other side */
void a5fill_take( A5Fill *f, const unsigned char *body, size_t n, int64_t now );

/* a RUNS, WANT or DONE that is due now. rtt in ms. the length, or 0. ask until it is 0 */
size_t a5fill_speak( A5Fill *f, int64_t now, int rtt, unsigned char body[A5F_BODY] );

/* the next FILL or LOW, to be sent when nothing else waits. the length, or 0 */
size_t a5fill_next( A5Fill *f, unsigned char body[A5F_BODY] );

/* the other side's input has ended, and how many blocks it has; the other side has all of ours */
int a5fill_other_ended( A5Fill *f, uint32_t *blocks );
int a5fill_other_full( A5Fill *f );

/* how it stands */
A5FillCount a5fill_count( A5Fill *f );

/* for the end: how many blocks at the end of our run the other side has not said that it holds. 0: it has all, older
   runs too. -1: it never said that it had our older runs, so nothing is known */
int64_t a5fill_unconfirmed( A5Fill *f );

/* to finish what stopped links left: of a run still being made, only what it had when we first heard of it is due */
void a5fill_finishing( A5Fill *f );

/* for the end: blocks of the other side's sound not here whole, not counting live sound not yet due. part: at fewer
   bits; none: missing */
void a5fill_due( A5Fill *f, int64_t *part, int64_t *none );
#endif
