/* aspstore: one session = one directory.
     session.db           sqlite (WAL): session, takes, log, mixes, notes, peers
     takes.<artist>/<iter>/<off>.a5t   immutable takes (takefile.h); the folder carries the first 12 hex digits of the artist
     tmp/                 takes in progress and generated tracks waiting to be adopted
     cache/               disposable (loop tank, checkpoints)
   a single writer (aspace) is assumed; readers may open read-only. see docs/DATA.md */
#ifndef ASPSTORE_H
#define ASPSTORE_H
#include <stdint.h>
#include <stddef.h>
#include "takefile.h"

typedef struct AspStore AspStore;

typedef struct
  {
  int64_t id;
  int64_t iter, off;
  char artist[33]; /* who recorded it: 32 hex digits */
  int64_t frames;
  int rate, channels, bits;
  char status[8]; /* trk | mix | off | legacy */
  } AspTake;

#define ASP_ERR 256
/* new session; descriptor_json is hashed (as given) into the session id. NULL on failure, err set */
AspStore *asp_create( const char *dir, const char *descriptor_json, char err[ASP_ERR] );

// open a session that is there; NULL on failure, err set
AspStore *asp_open( const char *dir, int readonly, char err[ASP_ERR] );

// close a session
void asp_close( AspStore *s );

// the session's id, 64 hex digits
const char *asp_session_id( AspStore *s );

// the session folder
const char *asp_dir( AspStore *s );

// this store's artist, 32 hex digits ("000..." if it has none yet)
const char *asp_artist( AspStore *s );

// the same, 16 bytes
const unsigned char *asp_artist_id( AspStore *s );

// this user's artist, from the config; made if create
int asp_artist_local( unsigned char id[ASP_ARTIST], int create );

/* the log: every action is an event. returns seq, or -1. */
int64_t asp_log( AspStore *s, const char *actor, const char *type, const char *args_json, int64_t tick );

// seq of the newest event
int64_t asp_log_last( AspStore *s );

// one event of the log
typedef void ( *AspLogCb )( int64_t seq, int64_t tick, const char *actor, const char *type, const char *args_json,
                            void *user );

// calls cb for each newer event, returns the last seq
int64_t asp_log_since( AspStore *s, int64_t after, AspLogCb cb, void *user );

// the same, but only the events already in the database: it never waits for the scribe. what is on its way comes the next time
int64_t asp_log_new( AspStore *s, int64_t after, AspLogCb cb, void *user );

// one event of the log, with its wall clock time
typedef void ( *AspLogCbW )( int64_t seq, int64_t tick, double wall, const char *actor, const char *type,
                             const char *args_json, void *user );

// the same, with the wall clock time of each event
int64_t asp_log_since_w( AspStore *s, int64_t after, AspLogCbW cb, void *user );

// the session's descriptor json (static buffer)
const char *asp_descriptor( AspStore *s );

/* takes. add writes pcm as a take (takefile.h), then adopts it: rename into place and commit the row and its
   take_added / take_state events in one transaction. a half-written take never has a row. */
int asp_take_add_d32( AspStore *s, int64_t iter, int64_t off, const char *d32_path, int channels, int rate,
                      const char *status, int64_t tick, AspTake *out );

/* a store of a running aspace starts a keeper (keeper.h): putting each adopted take in its place and making it safe on the disk, and
   the checkpoints of the log, happen in its thread, and the loop never waits for the disk. an adopted take is known at once, by the id
   it will have, and read from its part; its row (and take_added event) is made when the keeper has it in place and synced, so no
   other program ever finds a row without its file, and a power cut loses only takes that were not yet safe. asp_store_poll, called
   now and then from the loop, makes those rows. without a keeper (the offline tools) adopt does it all itself, before it returns. */
int asp_store_keeper( AspStore *s );

/* with the keeper comes a scribe (scribe.h): from then on every row (events, states, moves, levels, takes) is queued and written by
   its thread, in the order given, and the call returns at once with the seq or id the row will have. a call that reads waits until
   everything queued is in, so it never misses a row of ours; only looking up a take, asp_log_last and asp_log_new do not wait.
   a kill loses the rows still queued. where a row must be in before something else is done: mark after it, wait before that. */
int64_t asp_store_mark( AspStore *s );
void asp_store_wait( AspStore *s, int64_t mark );

/* a writer marks the log when it opens and closes the store. 1 if the last writer opened and never closed (it died; its pid in *pid),
   0 otherwise (also if that writer is still alive). for a store opened read write only */
int asp_store_crashed( AspStore *s, int64_t *pid );

/* put back a take a dead run left (see a5recover): the file at file (its place or its part), under its old id and slot; 0 if done */
int asp_take_restore( AspStore *s, int64_t id, int64_t iter, int64_t off, const char *file, const char *status );

// make the rows of takes the keeper has placed; returns how many
int asp_store_poll( AspStore *s );

/* a finished take already written at part (see asp_tmp_path, asp_tw_open): rename it to its place, row and events in one
   transaction. state_json NULL gives {"status":status}; "" stores no state (a move in progress will, when done). on failure the part file is left alone. */
int asp_take_adopt( AspStore *s, int64_t iter, int64_t off, const char *part, const char *status,
                    const char *state_json, int64_t tick, AspTake *out );

// a fresh name for a take in progress
int asp_tmp_path( AspStore *s, char *buf, size_t n );

// a take by id; 0 if found
int asp_take_get( AspStore *s, int64_t id, AspTake *out );

// this artist's take at an iteration and offset; 0 if found
int asp_take_find( AspStore *s, int64_t iter, int64_t off, AspTake *out );

// the file a take is in now
int asp_take_path( AspStore *s, const AspTake *t, char *buf, size_t n );

// a take's audio as raw d32, to a file or "-" for stdout
int asp_take_export_d32( AspStore *s, int64_t id, const char *out_path );

/* record a new state (any json object) for a take; appends a take_state event */
int64_t asp_take_set_state( AspStore *s, int64_t id, const char *state_json, const char *actor, int64_t tick );

// 1 if the space was recording when it last ran, 0 if safe, -1 if it never ran
int asp_last_live( AspStore *s );

// the levels of a take, a byte a tick (asppeaks.h); replaces any there are
int asp_peaks_set( AspStore *s, int64_t id, const uint8_t *v, int n );

// copy the levels into buf; returns the bytes, 0 if none
int asp_peaks_get( AspStore *s, int64_t id, uint8_t *buf, int cap );

// up to max take ids above after that have no levels yet, in order
int asp_peaks_need( AspStore *s, int64_t after, int64_t *ids, int max );

/* moves in progress: an additive job on a looping tape (tank += to - from; to off = take out, from off = put in). One row from the
   moment it is accepted until it is drained, so the table is empty after a clean close and after a kill is what to resume. A placement
   is six ints in the order of AspPlace: l, r, flip, gsh, pan, mixed; osrc/nsrc: which channel of a take stored with more each side hears, or -1 for all. pos = the first chip the move visited (-1 = none yet), pass = how many chips from there are written to the tank.
   add returns the id, or -1. */
typedef struct
  {
  int64_t id, take, pos, pass, stamp;
  int immediate, osrc, nsrc;
  int from[6], to[6];
  char state[300];
  } AspMove;

/* state: the take's state json after the move; the core stores it when the move is done, and a resumed move brings it back */
int64_t asp_move_add( AspStore *s, int64_t take, const int *from, const int *to, int osrc, int nsrc, int immediate,
                      const char *state );

// a move listed but not begun goes somewhere else
int asp_move_change( AspStore *s, int64_t id, const int *to, int immediate, const char *state );

/* record how far a move has got. the row may be written some time after the chips it speaks of, so it also says how to count the chips
   written since: stamp is the loop file's write number (aspchip.h) after which every chip written is one more for pass; -1 if chips
   written from here on are not the move's */
int asp_move_progress( AspStore *s, int64_t id, int64_t pos, int64_t pass, int64_t stamp );

// take a finished move off the list
int asp_move_done( AspStore *s, int64_t id );

// oldest first; returns how many
int asp_moves_list( AspStore *s, AspMove *out, int max );

/* the highest iteration a killed run may have left a take in that has no row (0: none); a5recover puts such takes back there */
int64_t asp_top_left( AspStore *s );

// named mixes label a log point: name one of the log as a mix
int asp_mix_name( AspStore *s, const char *name, int64_t seq );

// -1 if none
int64_t asp_mix_seq( AspStore *s, const char *name );

/* state as of log point `upto` (< 0 means now): take_state events replayed in order,
   a revert{to:N} event restoring the state as of N. cb is called once per take. */
typedef void ( *AspStateCb )( int64_t take_id, const char *state_json, void *user );

// replay the log and give cb the state of every take as of upto
int asp_fold( AspStore *s, int64_t upto, AspStateCb cb, void *user );

/* return to an earlier state: appends revert{to}; nothing is truncated */
int64_t asp_revert( AspStore *s, int64_t to_seq, const char *actor );

/* sha-256 (lowercase hex into out[65]); the session id is one */
void asp_sha256_buf( const void *p, size_t len, char out[65] );
#endif
