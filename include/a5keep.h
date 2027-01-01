/* a5keep: the store of a5tream. it keeps every run of sound, one's own and the other side's, and knows for every
   block how many low bits are still missing. blocks may come in any order, and get better later. no sockets; the only
   clock is for the flush.

   a run is one unbroken stretch of sending: one start of one program. it has the player's id (who) and an id of its
   own, so a program that is started again can never write over what it sent before. sound is 32 bit stereo at 48 kHz.

   a block is A5K_BLOCK frames, and is numbered from 0 by its sender's own count. 60 blocks are a tick.

   the level of a block is how many of its low bits are missing: 0 is the master, A5K_NONE is never received. silence
   that was received has a level like any other sound. a level only ever goes down.

   on disk, all little endian, written field by field with asp_st32 and asp_st64, never by copying a struct:

   DIR/WHO/RUN.s32   the samples, each block at its own place (block * A5K_BYTES). a block never received is a hole
   DIR/WHO/RUN.map   a head of A5K_HEAD bytes, then A5K_ROW bytes for each block: u32 level + 1 (0, as in a hole:
   never received), u32 crc32 (asp_crc32) of the block as it is at that level

     WHO is 32 and RUN 16 hex digits, small letters. the head:
       0   magic[8]  "a5keep" 0 1   the last byte is the version
       8   who[16]
       24  run[8]
       32  u32 rate, u32 channels, u32 frames in a block, u32 blocks (valid if closed)
       48  u32 closed: 1 the run has ended, and has that many blocks
       52  u32 begun, u32 begun_high: the time it began, seconds since 1970, for people only. nothing is decided by it
       60  u32 crc32 of the 60 bytes before

   it survives a kill and a power cut, by one rule: samples are written and flushed (fdatasync) first, and only then
   are their rows written and flushed. this is done about once a second, so that much can be lost. a better block has
   the same high bits as the one it replaces, so if the cut comes between the two, the old row is still true:
   **whoever reads a block clears the low bits that its row says are missing**, and the crc is of that. a row whose
   crc is wrong counts as never received.

   threads: one thread of its own does all writing. a5keep_put and a5keep_low only queue a copy, never wait for the
   disk, and may be called from the thread that carries live sound. the others may wait for the disk and must not be.
   all may be called from any thread at the same time. */
#ifndef A5KEEP_H
#define A5KEEP_H
#include <stddef.h>
#include <stdint.h>

#define A5K_BLOCK 160 /* frames */
#define A5K_CH 2
#define A5K_BYTES ( A5K_BLOCK * A5K_CH * 4 )
#define A5K_HEAD 64
#define A5K_ROW 8
#define A5K_NONE 32 /* the level of a block never received */
#define A5K_MOST 60 /* the most blocks in one call */

typedef struct A5Keep A5Keep; /* the store */
typedef struct A5KeepRun A5KeepRun; /* a run in it */

typedef struct
  {
  unsigned char who[16], run[8];
  } A5KeepName;

/* blocks from `first`, n of them, that all have this level */
typedef struct
  {
  uint32_t first, n;
  int level;
  } A5KeepSpan;

typedef struct
  {
  uint32_t blocks; /* one more than the last block held or, if closed, the blocks of the run */
  uint32_t whole, part, none; /* blocks at level 0, at 1 to 31, and never received. their sum is blocks */
  int closed;
  } A5KeepCount;

typedef struct
  {
  int64_t dropped; /* blocks refused because the queue was full, or lost to a disk fault */
  int64_t bad; /* blocks that a5keep_low did not improve: the wrong level, or the crc did not match */
  int fault; /* errno of the last disk fault, 0 if none */
  } A5KeepFault;

/* open the store, and make DIR if it is not there. queue: how many blocks may wait for the disk (300 are a second).
   one program at a time: a lock on DIR/lock, which the system lets go if the program dies. NULL and errno if it fails
   (EBUSY: in use) */
A5Keep *a5keep_open( const char *dir, int queue );

/* write and flush all that waits, and close. runs not closed by a5keep_end stay open on disk */
void a5keep_close( A5Keep *k );

/* the names of the runs held, in any order. returns how many there are, and fills in no more than most */
int a5keep_runs( A5Keep *k, A5KeepName *list, int most );

/* find a run; make: begin it if it is not there. a run that was cut off is read through and checked, which takes a
   second or more for an hour of sound: never call this from the thread that carries live sound. in a closed run a
   damaged block is found when it is read, and until then counts as held. a run has no more than 2^25 blocks (31
   hours). each open run holds two files. the pointer is good until a5keep_close. NULL if it is not there, or could
   not be made */
A5KeepRun *a5keep_run( A5Keep *k, const A5KeepName *name, int make );

/* n blocks of sound from `first`, whose low `level` bits are missing (they are cleared here, whatever they are). only
   blocks that this makes better are kept. 0 queued, -1 refused: the queue is full, n is out of range, or the run is
   closed and ends before */
int a5keep_put( A5KeepRun *r, uint32_t first, int n, int level, const int32_t *pcm );

/* missing bits for n blocks that are held at exactly level `from`: pcm has only the bits from - 1 down to `to`, all
   others 0. crc has for each block the crc32 that it must have at level `to`. a block that is at another level, or
   comes out with another crc, is left as it was and counted as bad. 0 queued, -1 refused, as above */
int a5keep_low( A5KeepRun *r, uint32_t first, int n, int from, int to, const int32_t *pcm, const uint32_t *crc );

/* read n blocks. level and crc (either may be NULL) get n values. what was queued before this call is seen. a block
   never received is silence, level A5K_NONE and crc 0. 0 ok, -1 a disk fault */
int a5keep_get( A5KeepRun *r, uint32_t first, int n, int32_t *pcm, int *level, uint32_t *crc );

/* what is missing, in order from block `first`: spans of equal level, 1 to A5K_NONE, before block `end`. a block past
   the last one held is missing too. returns how many spans were filled in, at most `most`. it reads memory only */
int a5keep_lacks( A5KeepRun *r, uint32_t first, uint32_t end, A5KeepSpan *list, int most );

/* the run has ended and has this many blocks. it still takes blocks before its end, and forgets any held past it. it
   cannot be made open again. 0 ok; -1 if it is closed already with another number */
int a5keep_end( A5KeepRun *r, uint32_t blocks );

/* wait until all that was queued before this call is flushed to the disk, rows too. 0 ok, -1 if there has been any disk
   fault since the store was opened */
int a5keep_sync( A5Keep *k );

/* how a run stands, and what has gone wrong since the store was opened */
A5KeepCount a5keep_count( A5KeepRun *r );
A5KeepFault a5keep_fault( A5Keep *k );

/* crc32 of one block as it is at a level: its low `level` bits cleared, then asp_crc32 of its little endian bytes */
uint32_t a5keep_crc( const int32_t *pcm, int level );
#endif
