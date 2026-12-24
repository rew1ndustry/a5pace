/* asptank: the loop. a .d64 file is chips back to back, one per tick (see aspchip.h for the 128 byte chip header:
   magic, iteration, pass, seq, peak, output gain, session, crcs). each chip is ASP_TICK frames of two s64 (L then R),
   all little endian; the last chip has what is left. there is no file header: every chip is complete in itself.
   the tank is a derived cache: asp_rebuild (aspengine.h) regenerates it from the store. */
#ifndef ASPTANK_H
#define ASPTANK_H
#include <stdint.h>
#include "a5tick.h"
#include "aspchip.h"

typedef struct AspTank AspTank;

// make a tank of silence; NULL on failure, err set
AspTank *asp_tank_create( const char *path, int64_t frames, int rate, char *err, int errn );

// open a tank, checking every chip header; NULL on failure, err set
AspTank *asp_tank_open( const char *path, char *err, int errn );

// close the tank
void asp_tank_close( AspTank *t );

// loop length in frames
int64_t asp_tank_frames( AspTank *t );

// loop iteration
uint64_t asp_tank_iter( AspTank *t );

// peak of the loop, peak to peak
uint64_t asp_tank_peak( AspTank *t );

// sample rate
int asp_tank_rate( AspTank *t );

// last log event the tank included when it was opened
uint64_t asp_tank_seq( AspTank *t );

// the highest stamp of any chip (aspchip.h): the number of the last write the core made to this file
uint64_t asp_tank_stamp( AspTank *t );

// 64 hex chars
int asp_tank_bind( AspTank *t, const char *session_hex );

// 1 if bound to it (or unbound)
int asp_tank_bound( AspTank *t, const char *session_hex );

// number of chips
uint32_t asp_tank_chips( AspTank *t );

// frames in chip k, 0 if there is none
int asp_tank_chip_frames( AspTank *t, uint32_t k );

/* the stream: chip k read or written whole, by handles of their own, so the tick reads chip k+1 and writes chip k with
   no seek (but the wrap from the last chip to the first). read: 0 good, -1 io, -2 bad header, -3 frames fail their crc.
   write: the caller sets iter, pass, seq, peak, out_shift, flags, stamp in h; the rest is filled in. mix has 2 * frames int64. */
int asp_tank_chip_read( AspTank *t, uint32_t k, AspChipHead *h, int64_t *mix );

// write chip k whole; 0 good, -1 failed
int asp_tank_chip_write( AspTank *t, uint32_t k, const AspChipHead *h, const int64_t *mix );

/* read every chip, crc and all, changing nothing: 0 all good, -1 not, err says which. for the tools, before they store a take
   and change a closed tank: a walk that met a bad chip would stop with the loop part changed */
int asp_tank_check( AspTank *t, char *err, int errn );

/* n frames at pos, wrapping round the loop. mix has 2n int64 */
int asp_tank_get( AspTank *t, int64_t pos, int64_t n, int64_t *mix );

// zero every chip, and the peak
int asp_tank_clear( AspTank *t );
#endif
