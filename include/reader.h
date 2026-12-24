/* reader: a thread that reads takes ahead of the loop, so that a tick does not wait for a file to be read and decoded. it decides
   nothing: it does the visits of a job (aspengine.h) before they are asked for, in the order they will be, and the loop is given
   each when it comes to that chip. one that is not ready is waited for, so what comes out does not depend on who was first. */
#ifndef READER_H
#define READER_H
#include "aspengine.h"

/* how many chips of each job are kept ready. each is a tick of sound, 77 kB */
#define ASP_AHEAD 3

typedef struct AspReader AspReader;
typedef struct AspAhead AspAhead;

// start the thread; NULL if it cannot
AspReader *asp_reader_start( void );

// end it and free it; the jobs it was given must have been closed
void asp_reader_stop( AspReader *r );

/* rest 1: a tick has begun, and the processor is the loop's (there may be only one): read nothing that is not being waited for.
   0: the tick is over, read on */
void asp_reader_rest( AspReader *r, int rest );

/* the job's visits from chip k on, k + 1, k + 2 ... round the loop, are to be read ahead. the job is the reader's from here on.
   NULL, and the job still the caller's, if there is no memory */
AspAhead *asp_ahead_open( AspReader *r, AspJob *j, int64_t loop, uint32_t k );

/* the next visit: what asp_job_cell gives for it (1 the last, 0 more, -1 failed), with add->n 0 if the job has nothing on that chip.
   pcm has room for 2 * ASP_TICK samples. waits if it is not ready. not to be called again after a 1 or a -1 */
int asp_ahead_next( AspAhead *a, int32_t *pcm, A5Add *add );

// no more is wanted: close the job and free it
void asp_ahead_close( AspAhead *a );
#endif
