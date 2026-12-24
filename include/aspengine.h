/* aspengine: the loop kept from the store. takes are immutable flac; the tank is the sum of
   those in the loop at their levels, so it can always be rebuilt from the store and the log. */
#ifndef ASPENGINE_H
#define ASPENGINE_H
#include "aspstore.h"
#include "asptank.h"

/* where a take sits in the loop: an output level per channel (a right shift, or ASP_LEV_OFF) and
   whether the source channels are swapped. a mono take feeds both outputs. */
typedef struct
  {
  int l, r, flip, gsh, pan, mixed;
  } AspPlace;

#define ASP_PLACE_OFF ( (AspPlace){ ASP_LEV_OFF, ASP_LEV_OFF, 0, 0, 0, 0 } )

/* an explicit mix (mixed != 0) replaces l, r and flip: gain gsh is a bit shift (absolute: +N left-shifts every sample N
   bits, louder; -N right-shifts, quieter), pan is a bit shift too (+N right: the left side shifted N bits more; -N left). a stereo take
   keeps both channels: its pan is stored but has no effect yet. shifts only, so a take taken out subtracts exactly
   what was added. */
#define ASP_GSH_MIN ( -ASP_LEV_MAX )
#define ASP_GSH_MAX ( -ASP_LEV_MIN )
#define ASP_PAN_MAX ASP_LEV_MAX

// 1 if two placements sound the same
int asp_place_eq( AspPlace a, AspPlace b );

// the bit shifts for the two outputs
void asp_place_shifts( AspPlace p, int mono, int *sl, int *sr );

// what an unmixed placement amounts to
void asp_place_to_mix( AspPlace p, int mono, int *gsh, int *pan );

/* a move: take the old placement of a take out of the loop and put the new one in, as one exact add-the-difference. the
   two placements may hear the take differently (a stereo feed replaced by its left channel as mono). a job reads the take
   as a stream and does it a slice at a time, so the tick loop is never held and no take is ever held in memory;
   asp_move_take runs one to the end. */
typedef struct AspJob AspJob;
/* a take file (takefile.h) whose frame 0 lies at tank position pos0. each side hears it through its own view: src is the one
   channel of it that is heard (mono), or -1 for the channels as stored. the file may be unlinked once the job is open */
AspJob *asp_job_open( const char *path, int64_t pos0, int64_t lo, int64_t hi, AspPlace from, int from_src, AspPlace to,
                      int to_src );

/* the same for a take of the store */
AspJob *asp_job_take( AspStore *s, int64_t take_id, int64_t lo, int64_t hi, AspPlace from, int from_src, AspPlace to,
                      int to_src );

// 1 done, 0 more, -1 error
int asp_job_step( AspJob *j, AspTank *t, int64_t budget_frames );

/* a job goes along the take from its start; a position of the loop is changed once for each loop-length of the take that
   lies over it, in turn. limit: how far along (in frames from the start of the take) it may go; asp_job_step has none. */
int asp_job_step_to( AspJob *j, AspTank *t, int64_t budget_frames, int64_t limit );

// the next frame of the take to be moved
int64_t asp_job_cursor( const AspJob *j );

/* go on from the start of tick k (ASP_TICK frames) of the take: seeks to the offset stacked when the job first streamed it, so a
   lap after the first costs no decoding of what lies before. 0 done; 1 not streamed that far yet; -1 out of its range */
int asp_job_goto( AspJob *j, int64_t k );

/* the chip path (the core's tick): the loop is chips of ASP_TICK frames (the last what is left, of `loop` frames in all), and a job is
   done to one chip at a time, in any order the head brings them. a take's frames lie at pos0 + f; a visit to chip k adds the next
   lap's share of the take to that chip's mix (2 * its frames int64), so a take longer than the loop arrives a lap at a time.
   returns 1 when the job is done (every chip it covers has had all its laps), 0 more, -1 failed. *cost gets the frames decoded added
   (streaming forward to a tick not met yet costs the ticks before it; a seek to one met before costs nothing) */
int asp_job_chip( AspJob *j, int64_t loop, uint32_t k, int64_t *mix, int64_t *cost );

// 1 if chip k still has a lap of this job to take
int asp_job_wants( AspJob *j, int64_t loop, uint32_t k );

// visits still owed, in all
int64_t asp_job_cells_left( const AspJob *j, int64_t loop );

// the chip the part asked for starts on: where a normal job begins
uint32_t asp_job_first_chip( AspJob *j, int64_t loop );

/* a resumed job: the visits already made were chips start, start + 1 ... (wrapping), n of them, each taking a lap if the job had one there */
int asp_job_replay( AspJob *j, int64_t loop, uint32_t start, int64_t n );

// before it has started: 1 if it is now nothing to do
int asp_job_retarget( AspJob *j, AspPlace to );

// frames it will touch, from pos0
int64_t asp_job_span( const AspJob *j );

// tank position of the take's first frame
int64_t asp_job_pos0( const AspJob *j );

// what it is moving from and to now
void asp_job_places( const AspJob *j, AspPlace *from, AspPlace *to, int *from_src, int *to_src );

// close the take and free the job
void asp_job_free( AspJob *j );

// move a take of the store from one placement to another, all at once
int asp_move_take( AspTank *t, AspStore *s, int64_t take_id, int src, int64_t lo, int64_t hi, AspPlace from,
                   AspPlace to );

/* the frames of an ordinary flac file as interleaved int32 (malloc'd, caller frees): for the tools that read other people's files */
int asp_pcm_load( const char *flac, int32_t **pcm, int64_t *frames, int *channels );

// largest |sample|: of channel src, or of all (-1)
int asp_take_peak( AspStore *s, int64_t take_id, int src, int64_t *peak );

/* the older call: same data, no swap */
int asp_apply_take( AspTank *t, AspStore *s, int64_t take_id, int64_t lo, int64_t hi, int ol, int orr, int nl, int nr );

// zero the whole tank and its peak
int asp_tank_clear( AspTank *t );

// then put in every take that is in the loop as of log point upto (< 0 = now)
int asp_rebuild( AspTank *t, AspStore *s, int64_t upto );

/* the last resort, never called by the core: make the loop file at path new from the store (any old file is removed), bound to the
   session. 0 on success; err says why not */
int asp_rebuild_file( AspStore *s, const char *path, char *err, int errn );

/* the take-state fields the engine reads from the json state */
typedef struct
  {
  char status[8];
  int l, r, flip, mono, src;
  int64_t gone, peak, len;
  int gsh, pan, mixed;
  } AspTakeState;

// read a take's state json into an AspTakeState
void asp_parse_state( const char *json, AspTakeState *st );
#endif
