/* keeper: a servant thread for what waits on the disk (the sync of a file, and a rename or a new folder on a card, which can wait behind that sync), so the loop never does. it decides nothing and shares nothing with
   the core but a short queue: files to be made durable (fdatasync, and fsync of the directories they sit in), tagged so the
   core can be told, without waiting, when each is safe; and the database's write ahead log folded back into the database now
   and then, on a connection of its own. the core never waits for it, except stopping at the end, which lets it finish. */
#ifndef KEEPER_H
#define KEEPER_H
#include <stdint.h>
#include <stddef.h>

typedef struct AspKeeper AspKeeper;
/* db: the session database to checkpoint every period_ms (NULL: none). NULL if the thread cannot start */
AspKeeper *asp_keeper_start( const char *db, int period_ms );

// queued; returns at once
void asp_keeper_settle( AspKeeper *k, int64_t tag, const char *path );

// make the folders, rename from to to, then settle it
void asp_keeper_place( AspKeeper *k, int64_t tag, const char *from, const char *to );

// tags made durable since last asked; never blocks
int asp_keeper_done( AspKeeper *k, int64_t *tags, int max );

/* a file made ahead of time (empty, in a folder made if need be): making one on a card can wait behind a sync, so the loop is
   given one already made. spare_get pops one that is ready, 0 if none yet */
void asp_keeper_spare( AspKeeper *k, const char *path );

// take a spare file that is ready, 0 if none yet
int asp_keeper_spare_get( AspKeeper *k, char *path, size_t n );

// how many checkpoints have been made
int asp_keeper_checkpoints( AspKeeper *k );

// finish the queue, join; asp_keeper_done still answers
void asp_keeper_stop( AspKeeper *k );

// free a stopped keeper
void asp_keeper_free( AspKeeper *k );

// the same work, here, waiting
void asp_settle_now( const char *path );
#endif
