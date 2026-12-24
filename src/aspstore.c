#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <signal.h>
#include "sqlite3.h"
#include "aspstore.h"
#include "aspdir.h"
#include "aspjson.h"
#include "codec.h"
#include "takefile.h"
#include "keeper.h"
#include "scribe.h"
#include "plat.h"
#include "schema_sql.h"

struct AspStore
  {
  sqlite3 *db;
  char dir[1024];
  char id[65];
  int readonly;
  unsigned char artist[ASP_ARTIST]; /* who is recording here: takes this store writes carry it */
  char artist_hex[2 * ASP_ARTIST + 1];
  AspKeeper *keeper;

  /* with a keeper there is a scribe too: rows go to it, and db is only used here when it has nothing to do (see quiet). rd is a
     connection of our own, for looking a take up or following the log without waiting for it */
  AspScribe *scribe;
  sqlite3 *rd;
  int64_t mark; /* the number of the last row given to the scribe */
  int64_t seq; /* the newest event, as far as we know: the rows given to the scribe are counted */
  int64_t next_move;
  int lost, told_lost; /* rows the scribe could not write, and how many of them the log has been told of */

  /* takes the keeper has not yet put in their place and made safe: known here, with their id, still at their part, and not yet in
     the database, so no other program is ever shown a take whose file is not where it should be */
  struct Pending
    {
    AspTake t;
    char part[1200];
    int64_t mark; /* its row has been given to the scribe, as this number (0: not yet) */
    } *pend;

  int npend;
  int64_t next_id;
  int spare_n;
  int crashed;
  int64_t crash_pid; /* the last run of a writer here did not close; its pid */
  };

// put "what: more" in the caller's error buffer, if it gave one
static void seterr( char *err, const char *what, const char *more )
  {
  if( err )
    snprintf( err, ASP_ERR, "%s%s%s", what, more ? ": " : "", more ? more : "" );
  }

// wall clock time, in seconds
static double now( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_REALTIME, &t );
  return t.tv_sec + t.tv_nsec / 1e9;
  }

// run SQL that returns no rows; 0 if it worked
static int run( AspStore *s, const char *sql )
  {
  return sqlite3_exec( s->db, sql, NULL, NULL, NULL ) == SQLITE_OK ? 0 : -1;
  }

// monotonic clock, in milliseconds
static double ms_now( void )
  {
  struct timespec t;
  clock_gettime( CLOCK_MONOTONIC, &t );
  return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
  }

/* --- rows: every write to the database in a run is one of these. without a scribe it is written at once; with one it is copied and
   queued, and the caller goes on --- */
enum
  {
  ROW_LOG, /* an event: a actor, b type, c args, tick */
  ROW_STATE, /* a take's state, as an event: id, a actor, c state, tick */
  ROW_PEAKS, /* id, blob of n bytes */
  ROW_MOVE, /* a move is listed: id (0: the next), take, a from, b to, c state, osrc, nsrc, now */
  ROW_MOVE_TO, /* it goes somewhere else: id, b to, c state, now */
  ROW_MOVE_AT, /* how far it has got: id, pos, pass, stamp */
  ROW_MOVE_DONE, /* id */
  ROW_TAKE, /* a take and its take_added event: t, b status, c first state or NULL, tick */
  ROW_PLACE /* no row: once those before it are safe, the keeper puts file a in its place b as take id */
  };

typedef struct
  {
  AspItem q;
  int what;
  int64_t id, take, tick, pos, pass, stamp;
  int osrc, nsrc, now, n;
  double wall;
  const char *a, *b, *c;
  const uint8_t *blob;
  AspTake t;
  } Row;

// wait until the scribe has written all it was given: from here to the next row given, the database is ours alone
static void quiet( AspStore *s )
  {
  if( s->scribe )
    asp_scribe_wait( s->scribe, s->mark );
  }

// the connection for a read that need not see rows still on their way
static sqlite3 *reading( AspStore *s )
  {
  if( s->rd )
    return s->rd;
  quiet( s );
  return s->db;
  }

// bind a tick: -1 is none
static void bind_tick( sqlite3_stmt *q, int at, int64_t tick )
  {
  if( tick < 0 )
    sqlite3_bind_null( q, at );
  else
    sqlite3_bind_int64( q, at, tick );
  }

static int64_t write_take( AspStore *s, const Row *r );

// the seq of the newest event in the database
static int64_t newest( AspStore *s )
  {
  sqlite3_stmt *q;
  int64_t v = -1;
  if( sqlite3_prepare_v2( s->db, "select coalesce(max(seq),0) from log", -1, &q, NULL ) )
    return -1;
  if( sqlite3_step( q ) == SQLITE_ROW )
    v = sqlite3_column_int64( q, 0 );
  sqlite3_finalize( q );
  return v;
  }

/* write one row, now. returns its seq or id if it is a new one, else 0; -1 failed */
static int64_t write_row( AspStore *s, const Row *r )
  {
  static const char *sql[] = {
    [ROW_LOG] = "insert into log(tick,wall,actor,type,args_json) values(?,?,?,?,?)",
    [ROW_STATE] = "insert into log(tick,wall,actor,type,args_json) values(?,?,?,'take_state',"
                  "json_object('take',?,'state',json(?)))",
    [ROW_PEAKS] = "insert or replace into peaks(take_id,n,data) values(?,?,?)",
    [ROW_MOVE] = "insert into moves(id,take_id,from_p,to_p,osrc,nsrc,immediate,pos,pass,state) "
                 "values(?,?,?,?,?,?,?,-1,0,?)",
    [ROW_MOVE_TO] = "update moves set to_p=?, immediate=?, state=? where id=?",
    [ROW_MOVE_AT] = "update moves set pos=?, pass=?, stamp=? where id=?",
    [ROW_MOVE_DONE] = "delete from moves where id=?",
  };
  sqlite3_stmt *q;

  if( r->what == ROW_TAKE )
    return write_take( s, r );
  if( r->what == ROW_PLACE )
    return 0;
  if( sqlite3_prepare_v2( s->db, sql[r->what], -1, &q, NULL ) )
    return -1;

  switch( r->what )
    {
  case ROW_LOG:
    bind_tick( q, 1, r->tick );
    sqlite3_bind_double( q, 2, r->wall );
    sqlite3_bind_text( q, 3, r->a, -1, SQLITE_STATIC );
    sqlite3_bind_text( q, 4, r->b, -1, SQLITE_STATIC );
    sqlite3_bind_text( q, 5, r->c, -1, SQLITE_STATIC );
    break;

  case ROW_STATE:
    bind_tick( q, 1, r->tick );
    sqlite3_bind_double( q, 2, r->wall );
    sqlite3_bind_text( q, 3, r->a, -1, SQLITE_STATIC );
    sqlite3_bind_int64( q, 4, r->id );
    sqlite3_bind_text( q, 5, r->c, -1, SQLITE_STATIC );
    break;

  case ROW_PEAKS:
    sqlite3_bind_int64( q, 1, r->id );
    sqlite3_bind_int( q, 2, r->n );
    sqlite3_bind_blob( q, 3, r->blob, r->n, SQLITE_STATIC );
    break;

  case ROW_MOVE:
    if( r->id > 0 ) /* else null: the database picks one */
      sqlite3_bind_int64( q, 1, r->id );
    sqlite3_bind_int64( q, 2, r->take );
    sqlite3_bind_text( q, 3, r->a, -1, SQLITE_STATIC );
    sqlite3_bind_text( q, 4, r->b, -1, SQLITE_STATIC );
    sqlite3_bind_int( q, 5, r->osrc );
    sqlite3_bind_int( q, 6, r->nsrc );
    sqlite3_bind_int( q, 7, r->now );
    sqlite3_bind_text( q, 8, r->c, -1, SQLITE_STATIC );
    break;

  case ROW_MOVE_TO:
    sqlite3_bind_text( q, 1, r->b, -1, SQLITE_STATIC );
    sqlite3_bind_int( q, 2, r->now );
    sqlite3_bind_text( q, 3, r->c, -1, SQLITE_STATIC );
    sqlite3_bind_int64( q, 4, r->id );
    break;

  case ROW_MOVE_AT:
    sqlite3_bind_int64( q, 1, r->pos );
    sqlite3_bind_int64( q, 2, r->pass );
    sqlite3_bind_int64( q, 3, r->stamp );
    sqlite3_bind_int64( q, 4, r->id );
    break;

  case ROW_MOVE_DONE:
    sqlite3_bind_int64( q, 1, r->id );
    break;
    }

  int ok = sqlite3_step( q ) == SQLITE_DONE;
  sqlite3_finalize( q );
  if( ! ok )
    return -1;

  if( r->what == ROW_LOG || r->what == ROW_STATE || r->what == ROW_MOVE )
    return sqlite3_last_insert_rowid( s->db );
  if( r->what == ROW_MOVE_TO || r->what == ROW_MOVE_AT ) /* there must have been such a move */
    return sqlite3_changes( s->db ) == 1 ? 0 : -1;
  return 0;
  }

// a row's own copy of a text (NULL stays NULL)
static const char *copy( const char *t )
  {
  return t ? strdup( t ) : NULL;
  }

/* a row is written, or handed to the scribe. returns what write_row does; from the scribe, the seq or id it will have */
static int64_t give( AspStore *s, const Row *r )
  {
  if( ! s->scribe )
    return write_row( s, r );

  Row *w = malloc( sizeof *w );
  if( ! w )
    return -1;
  *w = *r;
  w->a = copy( r->a );
  w->b = copy( r->b );
  w->c = copy( r->c );
  if( r->blob )
    {
    uint8_t *b = malloc( (size_t)r->n );
    if( b )
      memcpy( b, r->blob, (size_t)r->n );
    else
      w->n = 0;
    w->blob = b;
    }

  int64_t id = 0;
  if( r->what == ROW_MOVE )
    id = w->id = s->next_move++;
  if( r->what == ROW_LOG || r->what == ROW_STATE || r->what == ROW_TAKE )
    id = ++s->seq;

  s->mark = asp_scribe_put( s->scribe, &w->q );
  return id;
  }

/* write a list of rows in one transaction; -1, and nothing written, if the database would not have it. a single row that is
   refused (it breaks a rule of the table) is left out and noted in the log */
static int write_list( AspStore *s, const AspItem *list )
  {
  if( run( s, "begin immediate" ) )
    return -1;

  for( const AspItem *i = list; i; i = i->next )
    {
    const Row *r = (const Row *)i;
    if( write_row( s, r ) >= 0 )
      continue;
    if( sqlite3_get_autocommit( s->db ) ) /* the disk is full, or worse: the transaction is gone */
      return -1;

    char a[100];
    snprintf( a, sizeof a, "{\"what\":\"a row was refused\",\"kind\":%d,\"id\":%lld}", r->what, (long long)r->id );
    Row e = { .what = ROW_LOG, .a = "store", .b = "error", .c = a, .tick = -1, .wall = now() };
    write_row( s, &e );
    }

  if( run( s, "commit" ) )
    {
    run( s, "rollback" );
    return -1;
    }
  return 0;
  }

/* the scribe's work, in its thread. the takes among the rows go to the keeper only when the rows are in: a file must not be moved
   before the log says where from */
static void scribe_write( void *u, AspItem *list )
  {
  AspStore *s = u;
  int n = 0, rc = -1;

  for( int tries = 0; tries < 3 && rc; tries++ )
    rc = write_list( s, list );

  while( list )
    {
    Row *r = (Row *)list;
    list = list->next;
    if( r->what == ROW_PLACE )
      asp_keeper_place( s->keeper, r->id, r->a, r->b );
    free( (void *)r->a );
    free( (void *)r->b );
    free( (void *)r->c );
    free( (void *)r->blob );
    free( r );
    n++;
    }

  if( rc )
    {
    __atomic_add_fetch( &s->lost, n, __ATOMIC_RELAXED );
    fprintf( stderr, "aspstore: %d rows could not be written\n", n );
    }
  }

/* the artist: 128 random bits, made the first time aspace runs and kept in $XDG_CONFIG_HOME/aspace/artist (or
   ~/.config/aspace/artist). without create, none made: -1 if there is not one yet */
int asp_artist_local( unsigned char id[ASP_ARTIST], int create )
  {
  char dir[1024], path[1100], line[64];
  const char *x = getenv( "XDG_CONFIG_HOME" ), *h = getenv( "HOME" );
  if( x && *x )
    snprintf( dir, sizeof dir, "%s/aspace", x );
  else if( h && *h )
    snprintf( dir, sizeof dir, "%s/.config/aspace", h );
  else
    return -1;
  snprintf( path, sizeof path, "%s/artist", dir );

  FILE *f = fopen( path, "r" );
  int got = 0;
  if( f )
    {
    if( fgets( line, sizeof line, f ) && strlen( line ) >= 2 * ASP_ARTIST )
      {
      got = 1;
      for( int i = 0; i < ASP_ARTIST && got; i++ )
        {
        unsigned v;
        if( sscanf( line + 2 * i, "%2x", &v ) != 1 )
          got = 0;
        else
          id[i] = (unsigned char)v;
        }
      }
    fclose( f );
    }

  if( ! got && create )
    {

    FILE *u = fopen( "/dev/urandom", "rb" );
    if( ! u || fread( id, 1, ASP_ARTIST, u ) != ASP_ARTIST )
      {
      if( u )
        fclose( u );
      return -1;
      }
    fclose( u );

    asp_dir_make( dir );
    if( ! ( f = fopen( path, "w" ) ) )
      return -1;
    for( int i = 0; i < ASP_ARTIST; i++ )
      fprintf( f, "%02x", id[i] );
    fprintf( f, "\n" );
    fclose( f );
    got = 1;
    }

  return got ? 0 : -1;
  }

// put this machine's artist in the store, as bytes and as hex
static void load_artist( AspStore *s, int create )
  {
  asp_artist_local( s->artist, create ); /* zero until there is one */
  for( int i = 0; i < ASP_ARTIST; i++ )
    sprintf( s->artist_hex + 2 * i, "%02x", s->artist[i] );
  }

// open the database of a session folder and set up the store; the caller checks what is in it
static AspStore *opendb( const char *dir, int flags, char *err )
  {
  AspStore *s = calloc( 1, sizeof *s );
  char path[1100];
  snprintf( s->dir, sizeof s->dir, "%s", dir );
  snprintf( path, sizeof path, "%s/session.db", dir );
  s->readonly = ( flags & SQLITE_OPEN_READONLY ) != 0;

  if( sqlite3_open_v2( path, &s->db, flags, NULL ) != SQLITE_OK )
    {
    seterr( err, "cannot open", sqlite3_errmsg( s->db ) );
    sqlite3_close( s->db );
    free( s );
    return NULL;
    }

  sqlite3_busy_timeout( s->db, 5000 );
  /* the log is written from the tick loop and must never wait for the disk. NORMAL in WAL mode does not sync at a commit
     (a power cut can lose the last moments of log, never corrupt it); and the log is folded back into the database only
     here, at open and at close, not by a commit in the middle of a pass: a checkpoint on an sd card takes a second */
  if( ! s->readonly )
    {
    sqlite3_exec( s->db, "pragma synchronous=normal; pragma wal_autocheckpoint=0", NULL, NULL, NULL );
    sqlite3_wal_checkpoint_v2( s->db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL );
    }

  load_artist( s, ! s->readonly );
  s->next_id = 1;
  return s;
  }

/* a writer opens and closes the store with a mark in the log each time; an open with no close after it is a run that died. a writer
   still alive (kill 0) is not a crash, whatever its marks say: it is somebody else working here */
static void note_open( AspStore *s )
  {
  char a[60];
  snprintf( a, sizeof a, "{\"pid\":%d}", (int)getpid() );
  asp_log( s, "store", "store_open", a, -1 );
  }

// did the last writer die without closing? then mark that we are here
static void detect_crash( AspStore *s )
  {
  sqlite3_stmt *q;
  if( sqlite3_prepare_v2( s->db,
                          "select type, coalesce(json_extract(args_json,'$.pid'),0) from log where type in "
                          "('store_open','store_closed') order by seq desc limit 1",
                          -1, &q, NULL ) == SQLITE_OK &&
      sqlite3_step( q ) == SQLITE_ROW && ! strcmp( (const char *)sqlite3_column_text( q, 0 ), "store_open" ) )
    {

    int64_t pid = sqlite3_column_int64( q, 1 );
    if( ! ( pid > 0 && kill( (pid_t)pid, 0 ) == 0 ) )
      {
      s->crashed = 1;
      s->crash_pid = pid;
      }
    }
  sqlite3_finalize( q );

  note_open( s );
  }

// 1 if a run died here, and its pid
int asp_store_crashed( AspStore *s, int64_t *pid )
  {
  if( pid )
    *pid = s->crash_pid;
  return s->crashed;
  }

// make a new session in dir: folders, schema, the session row
AspStore *asp_create( const char *dir, const char *descriptor_json, char err[ASP_ERR] )
  {
  char sub[1100];
  struct stat st;
  if( ! stat( dir, &st ) )
    {
    char cmd[1100];
    (void)cmd;
    if( ! S_ISDIR( st.st_mode ) )
      {
      seterr( err, "not a directory", dir );
      return NULL;
      }
    snprintf( sub, sizeof sub, "%s/session.db", dir );
    if( ! stat( sub, &st ) )
      {
      seterr( err, "session already exists", dir );
      return NULL;
      }
    }

  snprintf( sub, sizeof sub, "%s/tmp", dir );
  if( asp_dir_make( sub ) )
    {
    seterr( err, "mkdir", sub );
    return NULL;
    }
  snprintf( sub, sizeof sub, "%s/cache", dir );
  asp_dir_make( sub );

  AspStore *s = opendb( dir, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, err );
  if( ! s )
    return NULL;

  char *msg = NULL;
  if( sqlite3_exec( s->db, SCHEMA_SQL, NULL, NULL, &msg ) != SQLITE_OK )
    {
    seterr( err, "schema", msg );
    sqlite3_free( msg );
    asp_close( s );
    return NULL;
    }

  asp_sha256_buf( descriptor_json, strlen( descriptor_json ), s->id );
  sqlite3_stmt *q;
  sqlite3_prepare_v2( s->db, "insert into session values(?,?,3,?)", -1, &q, NULL );
  sqlite3_bind_text( q, 1, s->id, -1, SQLITE_STATIC );
  sqlite3_bind_text( q, 2, descriptor_json, -1, SQLITE_STATIC );
  sqlite3_bind_double( q, 3, now() );
  int rc = sqlite3_step( q );
  sqlite3_finalize( q );
  if( rc != SQLITE_DONE )
    {
    seterr( err, "session row", sqlite3_errmsg( s->db ) );
    asp_close( s );
    return NULL;
    }

  asp_log( s, "store", "session_created", "{}", 0 );
  note_open( s );
  return s;
  }

// open a session that is there, checking and upgrading its schema
AspStore *asp_open( const char *dir, int readonly, char err[ASP_ERR] )
  {
  AspStore *s = opendb( dir, readonly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE, err );
  if( ! s )
    return NULL;

  sqlite3_stmt *q;
  if( sqlite3_prepare_v2( s->db, "select id from session limit 1", -1, &q, NULL ) != SQLITE_OK ||
      sqlite3_step( q ) != SQLITE_ROW )
    {
    seterr( err, "not a session", dir );
    if( q )
      sqlite3_finalize( q );
    asp_close( s );
    return NULL;
    }
  snprintf( s->id, sizeof s->id, "%s", (const char *)sqlite3_column_text( q, 0 ) );
  sqlite3_finalize( q );

  if( sqlite3_prepare_v2( s->db,
                          "select max((select coalesce(max(id),0) from takes), (select "
                          "coalesce(max(json_extract(args_json,'$.take')),0) from log where type='take_pending'))+1",
                          -1, &q, NULL ) == SQLITE_OK &&
      sqlite3_step( q ) == SQLITE_ROW )
    s->next_id = sqlite3_column_int64( q, 0 );
  sqlite3_finalize( q );

  if( sqlite3_prepare_v2( s->db, "select schema_version from session limit 1", -1, &q, NULL ) != SQLITE_OK ||
      sqlite3_step( q ) != SQLITE_ROW || ( sqlite3_column_int( q, 0 ) != 2 && sqlite3_column_int( q, 0 ) != 3 ) )
    {
    seterr( err, "a session of an older aspace (takes are kept in another way now)", dir );
    if( q )
      sqlite3_finalize( q );
    asp_close( s );
    return NULL;
    }
    {
    int v = ( sqlite3_reset( q ), sqlite3_step( q ),
              sqlite3_column_int( q, 0 ) ); /* a v2 session gets the peaks table the first time a writer opens it */
    if( v == 2 && ! s->readonly )
      run( s, "create table if not exists peaks(take_id INTEGER PRIMARY KEY, n INTEGER NOT NULL, data BLOB NOT NULL);"
              "update session set schema_version=3; pragma user_version=3;" );
    }
  sqlite3_finalize( q );

  if( ! s->readonly ) /* sessions made before the moves list get it here; the first, text-level shape (branch only, never filled) is replaced */
    {
    sqlite3_stmt *o;
    if( ! sqlite3_prepare_v2( s->db, "select 1 from moves limit 0", -1, &o, NULL ) )
      {
      sqlite3_finalize( o );
      if( sqlite3_prepare_v2( s->db, "select state from moves limit 0", -1, &o, NULL ) )
        run( s, "drop table moves;" );
      else
        sqlite3_finalize( o );
      }
    run( s, "create table if not exists moves(id INTEGER PRIMARY KEY, take_id INTEGER NOT NULL, from_p TEXT NOT NULL, "
            "to_p TEXT NOT NULL,"
            " osrc INTEGER NOT NULL, nsrc INTEGER NOT NULL, immediate INTEGER NOT NULL, pos INTEGER NOT NULL, pass "
            "INTEGER NOT NULL, state TEXT NOT NULL, stamp INTEGER NOT NULL DEFAULT -1);" );
    if( sqlite3_prepare_v2( s->db, "select stamp from moves limit 0", -1, &o, NULL ) )
      run( s, "alter table moves add column stamp INTEGER NOT NULL DEFAULT -1;" ); /* from before 2026-12-23 */
    else
      sqlite3_finalize( o );
    }

  if( ! s->readonly )
    detect_crash( s );
  return s;
  }

// close: let the keeper finish, mark the run as ended well, checkpoint
void asp_close( AspStore *s )
  {
  if( ! s )
    return;

  if( s->keeper )
    {
    quiet( s ); /* the scribe hands takes to the keeper: it must have handed over the last */
    asp_keeper_stop( s->keeper );
    asp_store_poll( s );
    asp_scribe_stop( s->scribe );
    s->scribe = NULL;
    sqlite3_close( s->rd );
    s->rd = NULL;
      {
      char sp[1200];
      while( asp_keeper_spare_get( s->keeper, sp, sizeof sp ) )
        unlink( sp );
      } /* spares not used are not left */
    asp_keeper_free( s->keeper );
    s->keeper = NULL;
    } /* it finishes what it was given, and we say so */

  free( s->pend );

  if( ! s->readonly )
    {
    char a[60];
    snprintf( a, sizeof a, "{\"pid\":%d}", (int)getpid() );
    asp_log( s, "store", "store_closed", a, -1 ); /* the mark of a run that ended as it should */
    sqlite3_wal_checkpoint_v2( s->db, NULL, SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL );
    }

  sqlite3_close( s->db );
  free( s );
  }

// the id of the session (a hash of its descriptor)
const char *asp_session_id( AspStore *s )
  {
  return s->id;
  }

static void spare_request( AspStore *s );

/* start the scribe. its rows are numbered here, before they are written. without it (no thread to be had) rows are written as
   they come, as they are with no keeper */
static void scribe_begin( AspStore *s, const char *db )
  {
  sqlite3_stmt *q;

  s->seq = newest( s );
  s->next_move = 1;
  if( ! sqlite3_prepare_v2( s->db, "select coalesce(max(id),0)+1 from moves", -1, &q, NULL ) )
    {
    if( sqlite3_step( q ) == SQLITE_ROW )
      s->next_move = sqlite3_column_int64( q, 0 );
    sqlite3_finalize( q );
    }

  if( sqlite3_open_v2( db, &s->rd, SQLITE_OPEN_READONLY, NULL ) != SQLITE_OK )
    {
    sqlite3_close( s->rd );
    s->rd = NULL;
    }
  else
    sqlite3_busy_timeout( s->rd, 5000 );

  s->scribe = asp_scribe_start( scribe_write, s );
  }

// start the keeper thread, with two spare take files, and the scribe
int asp_store_keeper( AspStore *s )
  {
  char db[1100];
  if( s->readonly || s->keeper )
    return -1;

  snprintf( db, sizeof db, "%s/session.db", s->dir );
  s->keeper = asp_keeper_start( db, 30000 );
  if( ! s->keeper )
    return -1;

  spare_request( s );
  spare_request( s );
  scribe_begin( s, db );
  return 0;
  }

// a number for the rows given so far, to wait for with asp_store_wait
int64_t asp_store_mark( AspStore *s )
  {
  return s->mark;
  }

// wait until those rows are in the database
void asp_store_wait( AspStore *s, int64_t mark )
  {
  if( s->scribe )
    asp_scribe_wait( s->scribe, mark );
  }

static int commit_take( AspStore *s, const AspTake *t, const char *state_json, const char *status, int64_t tick );

// a take the keeper has done with (tag is its id, negative if it did not get to its place): make its row; 1 if made
static int placed( AspStore *s, int64_t tag )
  {
  int64_t id = tag < 0 ? -tag : tag;
  int j = 0;

  while( j < s->npend && s->pend[j].t.id != id )
    j++;
  if( j == s->npend )
    return 0;

  AspTake t = s->pend[j].t;
  int bad = tag < 0 || commit_take( s, &t, NULL, t.status, -1 );
  if( ! bad && s->scribe )
    {
    s->pend[j].mark = s->mark; /* it is known from here until its row is in */
    return 0;
    }

  s->pend[j] = s->pend[--s->npend];
  if( bad )
    {
    char a[100];
    snprintf( a, sizeof a, "{\"what\":\"take %lld not put in its place\"}", (long long)id );
    asp_log( s, "store", "error", a, -1 );
    }
  return ! bad;
  }

// take what the keeper has finished and make the rows of those takes; returns how many are now in
int asp_store_poll( AspStore *s )
  {
  int64_t tag[16];
  int n, total = 0;

  if( ! s->keeper )
    return 0;

  while( ( n = asp_keeper_done( s->keeper, tag, 16 ) ) > 0 )
    for( int i = 0; i < n; i++ )
      total += placed( s, tag[i] );

  if( ! s->scribe )
    return total;

  int64_t in = asp_scribe_written( s->scribe );
  for( int j = s->npend - 1; j >= 0; j-- )
    if( s->pend[j].mark && s->pend[j].mark <= in )
      {
      s->pend[j] = s->pend[--s->npend];
      total++;
      }

  int lost = __atomic_load_n( &s->lost, __ATOMIC_RELAXED );
  if( lost != s->told_lost )
    {
    char a[100];
    snprintf( a, sizeof a, "{\"what\":\"rows not written\",\"rows\":%d}", lost - s->told_lost );
    s->told_lost = lost;
    asp_log( s, "store", "error", a, -1 );
    }
  else if( in == s->mark ) /* all is in: another program may have added events of its own, so count again */
    s->seq = newest( s );
  return total;
  }

/* was the space recording when it last ran? 1 live, 0 safe, -1 never ran: the newest of safe_on, safe_off and core_open in the log */
int asp_last_live( AspStore *s )
  {
  sqlite3_stmt *q;
  int v = -1;

  quiet( s );
  if( sqlite3_prepare_v2(
          s->db,
          "select type, args_json from log where type in ('safe_on','safe_off','core_open') order by seq desc limit 1",
          -1, &q, NULL ) )
    return -1;
  if( sqlite3_step( q ) == SQLITE_ROW )
    {
    const char *t = (const char *)sqlite3_column_text( q, 0 ), *j = (const char *)sqlite3_column_text( q, 1 );
    if( ! strcmp( t, "safe_off" ) )
      v = 1;
    else if( ! strcmp( t, "safe_on" ) )
      v = 0;
    else if( j && asp_json_int( j, "live", 0 ) == 1 )
      v = 1;
    else
      v = 0;
    }
  sqlite3_finalize( q );
  return v;
  }

/* levels of a take, a byte a tick (asppeaks.h) */
int asp_peaks_set( AspStore *s, int64_t id, const uint8_t *v, int n )
  {
  if( s->readonly || id <= 0 || n <= 0 )
    return -1;

  Row r = { .what = ROW_PEAKS, .id = id, .blob = v, .n = n };
  return give( s, &r ) < 0 ? -1 : 0;
  }

// copy a take's levels into buf; returns how many bytes
int asp_peaks_get( AspStore *s, int64_t id, uint8_t *buf, int cap )
  {
  sqlite3_stmt *q;
  int n = 0;

  quiet( s );
  if( sqlite3_prepare_v2( s->db, "select data from peaks where take_id=?", -1, &q, NULL ) )
    return 0;
  sqlite3_bind_int64( q, 1, id );
  if( sqlite3_step( q ) == SQLITE_ROW )
    {
    n = sqlite3_column_bytes( q, 0 );
    if( n > cap )
      n = cap;
    memcpy( buf, sqlite3_column_blob( q, 0 ), (size_t)n );
    }
  sqlite3_finalize( q );
  return n;
  }

// ids above after of takes that have no levels yet
int asp_peaks_need( AspStore *s, int64_t after, int64_t *ids, int max )
  {
  sqlite3_stmt *q;
  int n = 0;

  quiet( s );
  if( sqlite3_prepare_v2(
          s->db, "select id from takes where id>? and id not in (select take_id from peaks) order by id limit ?", -1,
          &q, NULL ) )
    return 0;
  sqlite3_bind_int64( q, 1, after );
  sqlite3_bind_int( q, 2, max );
  while( sqlite3_step( q ) == SQLITE_ROW && n < max )
    ids[n++] = sqlite3_column_int64( q, 0 );
  sqlite3_finalize( q );
  return n;
  }

/* moves in progress (see include/aspstore.h) */
// a place as the text kept in the moves table
static void place_text( const int *p, char *b, size_t n )
  {
  snprintf( b, n, "%d %d %d %d %d %d", p[0], p[1], p[2], p[3], p[4], p[5] );
  }

// the reverse; all zeroes if the text is not a place
static void place_read( const char *t, int *p )
  {
  if( ! t || sscanf( t, "%d %d %d %d %d %d", p, p + 1, p + 2, p + 3, p + 4, p + 5 ) != 6 )
    for( int i = 0; i < 6; i++ )
      p[i] = 0;
  }

// add a move to the list; returns its id, or -1
int64_t asp_move_add( AspStore *s, int64_t take, const int *from, const int *to, int osrc, int nsrc, int immediate,
                      const char *state )
  {
  char f[64], t[64];
  if( s->readonly || take <= 0 )
    return -1;

  place_text( from, f, sizeof f );
  place_text( to, t, sizeof t );
  Row r = { .what = ROW_MOVE, .take = take, .a = f, .b = t, .c = state ? state : "" };
  r.osrc = osrc;
  r.nsrc = nsrc;
  r.now = immediate != 0;
  return give( s, &r );
  }

/* a move listed but not begun goes somewhere else */
int asp_move_change( AspStore *s, int64_t id, const int *to, int immediate, const char *state )
  {
  char t[64];
  if( s->readonly )
    return -1;

  place_text( to, t, sizeof t );
  Row r = { .what = ROW_MOVE_TO, .id = id, .b = t, .c = state ? state : "", .now = immediate != 0 };
  return give( s, &r ) < 0 ? -1 : 0;
  }

/* the highest iteration a killed run may have left a take in that has no row. handed to the keeper: take_pending says so. being
   recorded: its "new" has no end after it. the generated 90000 series does not count */
int64_t asp_top_left( AspStore *s )
  {
  static const char sql[] =
      "select coalesce(max(i),0) from ("
      " select json_extract(args_json,'$.iter') i from log where type='take_pending'"
      " union all"
      " select i from (select type, json_extract(args_json,'$.iter') i, lead(type) over (order by seq) nx"
      "                from log where type in ('new','end','discarded'))"
      "  where type='new' and coalesce(nx,'new')='new'"
      ") where i<90000";
  sqlite3_stmt *q;
  int64_t top = 0;

  quiet( s );
  if( sqlite3_prepare_v2( s->db, sql, -1, &q, NULL ) )
    return 0;
  if( sqlite3_step( q ) == SQLITE_ROW )
    top = sqlite3_column_int64( q, 0 );
  sqlite3_finalize( q );
  return top;
  }

// record how far a move has got
int asp_move_progress( AspStore *s, int64_t id, int64_t pos, int64_t pass, int64_t stamp )
  {
  if( s->readonly )
    return -1;

  Row r = { .what = ROW_MOVE_AT, .id = id, .pos = pos, .pass = pass, .stamp = stamp };
  return give( s, &r ) < 0 ? -1 : 0;
  }

// take a finished move off the list
int asp_move_done( AspStore *s, int64_t id )
  {
  if( s->readonly )
    return -1;

  Row r = { .what = ROW_MOVE_DONE, .id = id };
  return give( s, &r ) < 0 ? -1 : 0;
  }

// read the listed moves, oldest first
int asp_moves_list( AspStore *s, AspMove *out, int max )
  {
  sqlite3_stmt *q;
  int n = 0;

  quiet( s );
  if( sqlite3_prepare_v2(
          s->db, "select id,take_id,from_p,to_p,osrc,nsrc,immediate,pos,pass,state,stamp from moves order by id", -1,
          &q, NULL ) )
    return 0;
  while( n < max && sqlite3_step( q ) == SQLITE_ROW )
    {
    AspMove *m = &out[n++];
    m->id = sqlite3_column_int64( q, 0 );
    m->take = sqlite3_column_int64( q, 1 );
    place_read( (const char *)sqlite3_column_text( q, 2 ), m->from );
    place_read( (const char *)sqlite3_column_text( q, 3 ), m->to );
    m->osrc = sqlite3_column_int( q, 4 );
    m->nsrc = sqlite3_column_int( q, 5 );
    m->immediate = sqlite3_column_int( q, 6 );
    m->pos = sqlite3_column_int64( q, 7 );
    m->pass = sqlite3_column_int64( q, 8 );
    snprintf( m->state, sizeof m->state, "%s", (const char *)sqlite3_column_text( q, 9 ) );
    m->stamp = sqlite3_column_int64( q, 10 );
    }
  sqlite3_finalize( q );
  return n;
  }

// the session folder
const char *asp_dir( AspStore *s )
  {
  return s->dir;
  }

// our artist id as hex
const char *asp_artist( AspStore *s )
  {
  return s->artist_hex;
  }

// our artist id as bytes
const unsigned char *asp_artist_id( AspStore *s )
  {
  return s->artist;
  }

// add an event to the log; tick -1 means none; returns its seq
int64_t asp_log( AspStore *s, const char *actor, const char *type, const char *args_json, int64_t tick )
  {
  Row r = { .what = ROW_LOG, .a = actor, .b = type, .c = args_json ? args_json : "{}", .tick = tick, .wall = now() };
  return give( s, &r );
  }

// the seq of the newest event
int64_t asp_log_last( AspStore *s )
  {
  return s->scribe ? s->seq : newest( s );
  }

#define TAKE_COLS "id,iter,off,artist,frames,rate,channels,bits,status"

// fill an AspTake from a row selected with TAKE_COLS
static void take_row( sqlite3_stmt *q, AspTake *t )
  {
  t->id = sqlite3_column_int64( q, 0 );
  t->iter = sqlite3_column_int64( q, 1 );
  t->off = sqlite3_column_int64( q, 2 );
  snprintf( t->artist, sizeof t->artist, "%s", sqlite3_column_text( q, 3 ) );
  t->frames = sqlite3_column_int64( q, 4 );
  t->rate = sqlite3_column_int( q, 5 );
  t->channels = sqlite3_column_int( q, 6 );
  t->bits = sqlite3_column_int( q, 7 );
  snprintf( t->status, sizeof t->status, "%s", sqlite3_column_text( q, 8 ) );
  }

// look a take up by id, among the pending ones and in the database
int asp_take_get( AspStore *s, int64_t id, AspTake *out )
  {
  for( int j = 0; j < s->npend; j++ )
    if( s->pend[j].t.id == id )
      {
      *out = s->pend[j].t;
      return 0;
      }
  sqlite3_stmt *q;
  int rc = -1;
  sqlite3_prepare_v2( reading( s ), "select " TAKE_COLS " from takes where id=?", -1, &q, NULL );
  sqlite3_bind_int64( q, 1, id );
  if( sqlite3_step( q ) == SQLITE_ROW )
    {
    take_row( q, out );
    rc = 0;
    }
  sqlite3_finalize( q );
  return rc;
  }

// look up our take at an iteration and offset
int asp_take_find( AspStore *s, int64_t iter, int64_t off, AspTake *out )
  {
  for( int j = 0; j < s->npend; j++ )
    if( s->pend[j].t.iter == iter && s->pend[j].t.off == off )
      {
      *out = s->pend[j].t;
      return 0;
      }
  sqlite3_stmt *q;
  int rc = -1;
  sqlite3_prepare_v2( reading( s ), "select " TAKE_COLS " from takes where artist=? and iter=? and off=?", -1, &q,
                      NULL );
  sqlite3_bind_text( q, 1, s->artist_hex, -1, SQLITE_STATIC );
  sqlite3_bind_int64( q, 2, iter );
  sqlite3_bind_int64( q, 3, off );
  if( sqlite3_step( q ) == SQLITE_ROW )
    {
    take_row( q, out );
    rc = 0;
    }
  sqlite3_finalize( q );
  return rc;
  }

/* takes.<first 12 of the artist>/<iter>/<off>.a5t: the folder names the artist, the file name has no prefix; the header has all of it */
int asp_take_path( AspStore *s, const AspTake *t, char *buf, size_t n )
  {
  for( int j = 0; j < s->npend; j++ ) /* not yet in its place (unless the keeper has just put it there) */
    if( s->pend[j].t.id == t->id && ! access( s->pend[j].part, F_OK ) )
      return snprintf( buf, n, "%s", s->pend[j].part ) < (int)n ? 0 : -1;
  return snprintf( buf, n, "%s/takes.%.12s/%lld/%lld.a5t", s->dir, t->artist, (long long)t->iter, (long long)t->off ) <
                 (int)n
             ? 0
             : -1;
  }

// frame sink: write samples as little endian 32 bit
static int to_d32( const int32_t *pcm, unsigned frames, int ch, void *u )
  {
  FILE *f = u;
  unsigned char b[4 * 4096];
  size_t total = (size_t)frames * ch, n = 0;
  while( n < total )
    {
    size_t k = total - n < 4096 ? total - n : 4096;
    for( size_t i = 0; i < k; i++ )
      asp_st32( b + 4 * i, (uint32_t)pcm[n + i] ); /* little endian on disk whatever the host */
    if( fwrite( b, 4, k, f ) != k )
      return -1;
    n += k;
    }
  return 0;
  }

// write a take's audio as raw d32 to a file, or to stdout for "-"
int asp_take_export_d32( AspStore *s, int64_t id, const char *out_path )
  {
  AspTake t;
  char p[1200];
  if( asp_take_get( s, id, &t ) || asp_take_path( s, &t, p, sizeof p ) )
    return -1;
  FILE *f = strcmp( out_path, "-" ) ? fopen( out_path, "wb" ) : stdout;
  if( ! f )
    return -1;
  int rc = asp_take_frames( p, -1, to_d32, f );
  if( f == stdout )
    fflush( stdout );
  else if( fclose( f ) )
    rc = -1;
  return rc;
  }

// log a take's new state; returns the event's seq
int64_t asp_take_set_state( AspStore *s, int64_t id, const char *state_json, const char *actor, int64_t tick )
  {
  Row r = { .what = ROW_STATE, .id = id, .a = actor, .c = state_json, .tick = tick, .wall = now() };
  return give( s, &r );
  }

/* the row of a take, its take_added event and (if given) its first state. the caller has begun a transaction */
static int64_t write_take( AspStore *s, const Row *r )
  {
  const AspTake *t = &r->t;
  char args[200];
  sqlite3_stmt *q;

  if( sqlite3_prepare_v2(
          s->db,
          "insert into takes(id,artist,iter,off,frames,rate,channels,bits,status,t_start) values(?,?,?,?,?,?,?,?,?,?)",
          -1, &q, NULL ) )
    return -1;
  if( t->id > 0 )
    sqlite3_bind_int64( q, 1, t->id );
  else
    sqlite3_bind_null( q, 1 );
  sqlite3_bind_text( q, 2, t->artist, -1, SQLITE_STATIC );
  sqlite3_bind_int64( q, 3, t->iter );
  sqlite3_bind_int64( q, 4, t->off );
  sqlite3_bind_int64( q, 5, t->frames );
  sqlite3_bind_int( q, 6, t->rate );
  sqlite3_bind_int( q, 7, t->channels );
  sqlite3_bind_int( q, 8, t->bits );
  sqlite3_bind_text( q, 9, r->b, -1, SQLITE_STATIC );
  sqlite3_bind_double( q, 10, r->wall );

  int rc = sqlite3_step( q );
  sqlite3_finalize( q );
  if( rc != SQLITE_DONE )
    return -1;

  int64_t id = sqlite3_last_insert_rowid( s->db );
  snprintf( args, sizeof args, "{\"take\":%lld,\"iter\":%lld,\"off\":%lld}", (long long)id, (long long)t->iter,
            (long long)t->off );
  Row ev = { .what = ROW_LOG, .a = "aspace", .b = "take_added", .c = args, .tick = r->tick, .wall = r->wall };
  int64_t seq = write_row( s, &ev );
  if( r->c )
    {
    Row st = { .what = ROW_STATE, .id = id, .a = "aspace", .c = r->c, .tick = r->tick, .wall = r->wall };
    seq = write_row( s, &st );
    }
  return seq;
  }

/* the same as a transaction of its own; with a scribe, one of the rows it is given */
static int commit_take( AspStore *s, const AspTake *t, const char *state_json, const char *status, int64_t tick )
  {
  Row r = { .what = ROW_TAKE, .t = *t, .b = status, .c = state_json, .tick = tick, .wall = now() };

  if( s->scribe )
    return give( s, &r ) < 0 ? -1 : 0;
  if( run( s, "begin immediate" ) )
    return -1;
  if( write_take( s, &r ) < 0 || run( s, "commit" ) )
    {
    run( s, "rollback" );
    return -1;
    }
  return 0;
  }

// take a finished part file into the store as a new take
int asp_take_adopt( AspStore *s, int64_t iter, int64_t off, const char *part, const char *status,
                    const char *state_json, int64_t tick, AspTake *out )
  {
  char dst[1200], dir[1200], st[200];
  AspHdr h;
  AspTake dummy, t;

  if( s->readonly )
    return -1;
  if( ! out )
    out = &dummy;
  if( ! asp_take_find( s, iter, off, &dummy ) )
    return -1; /* takes are never overwritten */

  if( asp_take_header( part, &h ) || ! h.finished || memcmp( h.artist, s->artist, ASP_ARTIST ) )
    return -1;

  memset( &t, 0, sizeof t );
  t.iter = iter;
  t.off = off;
  snprintf( t.artist, sizeof t.artist, "%s", s->artist_hex );
  t.frames = (int64_t)h.frames;
  t.rate = h.rate;
  t.channels = h.channels;
  t.bits = h.bits;
  snprintf( t.status, sizeof t.status, "%s", status );

  if( asp_take_path( s, &t, dst, sizeof dst ) )
    return -1;

  int nostate = state_json && ! state_json[0]; /* "": none yet, a move will store it when it is done */
  if( ! state_json )
    {
    snprintf( st, sizeof st, "{\"status\":\"%s\"}", status );
    state_json = st;
    }

  if( s->keeper )
    {
    /* the loop does not touch the card: the keeper puts the file in its place and makes it safe, and when it has, the row is
       made (asp_store_poll). until then the take is known here, by the id it will have, and read from its part */
    t.id = s->next_id++;
    s->pend = realloc( s->pend, ( s->npend + 1 ) * sizeof *s->pend );
    s->pend[s->npend].t = t;
    s->pend[s->npend].mark = 0;
    snprintf( s->pend[s->npend].part, sizeof s->pend[0].part, "%s", part );
    s->npend++;
    if( ! nostate )
      asp_take_set_state( s, t.id, state_json, "aspace", tick );
      {
      char a[1400];
      const char *nm = strrchr( part, '/' ); /* what a recovery needs to find the take again if the row is never made */
      snprintf( a, sizeof a, "{\"take\":%lld,\"iter\":%lld,\"off\":%lld,\"part\":\"%s\"}", (long long)t.id,
                (long long)iter, (long long)off, nm ? nm + 1 : part );
      asp_log( s, "aspace", "take_pending", a, tick );
      }

    Row r = { .what = ROW_PLACE, .id = t.id, .a = part, .b = dst };
    if( s->scribe )
      give( s, &r ); /* after the row above is in: a kill must not find the file moved and nothing said */
    else
      asp_keeper_place( s->keeper, t.id, part, dst );
    *out = t;
    return 0;
    }

  snprintf( dir, sizeof dir, "%s", dst );
  *strrchr( dir, '/' ) = 0;
  if( asp_dir_make( dir ) || ! access( dst, F_OK ) || rename( part, dst ) )
    return -1;
  asp_settle_now( dst ); /* safe on the disk before there is a row */
  if( commit_take( s, &t, nostate ? NULL : state_json, status, tick ) )
    return -1;
  return asp_take_find( s, iter, off, out );
  }

/* a take that was in flight when a run died: its file (at its place, or still at its part), its id and its slot, from the log */
int asp_take_restore( AspStore *s, int64_t id, int64_t iter, int64_t off, const char *file, const char *status )
  {
  char dst[1200], dir[1200];
  AspHdr h;
  AspTake t, dummy;

  if( s->readonly || ! asp_take_get( s, id, &dummy ) || ! asp_take_find( s, iter, off, &dummy ) )
    return -1;
  if( asp_take_header( file, &h ) || ! h.finished || memcmp( h.artist, s->artist, ASP_ARTIST ) )
    return -1;

  memset( &t, 0, sizeof t );
  t.id = id;
  t.iter = iter;
  t.off = off;
  snprintf( t.artist, sizeof t.artist, "%s", s->artist_hex );
  t.frames = (int64_t)h.frames;
  t.rate = h.rate;
  t.channels = h.channels;
  t.bits = h.bits;
  snprintf( t.status, sizeof t.status, "%s", status );

  if( asp_take_path( s, &t, dst, sizeof dst ) )
    return -1;

  if( strcmp( file, dst ) )
    {
    snprintf( dir, sizeof dir, "%s", dst );
    *strrchr( dir, '/' ) = 0;
    if( asp_dir_make( dir ) || ! access( dst, F_OK ) || rename( file, dst ) )
      return -1;
    }

  asp_settle_now( dst );
  return commit_take( s, &t, NULL, status, -1 );
  }

// make a take from a raw d32 file
int asp_take_add_d32( AspStore *s, int64_t iter, int64_t off, const char *d32_path, int channels, int rate,
                      const char *status, int64_t tick, AspTake *out )
  {
  char part[1200];
  AspTake dummy;

  if( s->readonly )
    return -1;
  if( ! asp_take_find( s, iter, off, &dummy ) )
    return -1;
  if( asp_tmp_path( s, part, sizeof part ) )
    return -1; /* one counter for every temporary name, so it can never be the input's */

  FILE *f = fopen( d32_path, "rb" );
  AspTakeW *w = f ? asp_tw_open( part, s->artist, channels, rate, 0 ) : NULL;
  if( ! w )
    {
    if( f )
      fclose( f );
    return -1;
    }

  int32_t buf[4096 * ASP_CODEC_MAXCH];
  unsigned char raw[sizeof buf];
  size_t got;
  int rc = 0;

  while( ! rc && ( got = fread( raw, 4 * (size_t)channels, 4096, f ) ) > 0 )
    {
    for( size_t i = 0; i < got * channels; i++ )
      buf[i] = (int32_t)asp_ld32( raw + 4 * i ); /* d32 is little endian on disk */
    rc = asp_tw_put( w, buf, (unsigned)got );
    }

  fclose( f );
  if( asp_tw_close( w, 0, NULL ) || rc || asp_take_adopt( s, iter, off, part, status, NULL, tick, out ) )
    {
    unlink( part );
    return -1;
    }
  return 0;
  }

/* with a keeper, the next take's file is already made: asked for ahead of time, so the loop never makes one (on a card, making a
   file can wait behind a sync). two are kept ready */
static void spare_request( AspStore *s )
  {
  char p[1200];
  snprintf( p, sizeof p, "%s/tmp/spare_%d_%d.part", s->dir, (int)getpid(), s->spare_n++ );
  asp_keeper_spare( s->keeper, p );
  }

// a name for a new temporary file: a spare the keeper has made, if there is one
int asp_tmp_path( AspStore *s, char *buf, size_t n )
  {
  static int serial;
  char dir[1200];
  if( s->keeper && asp_keeper_spare_get( s->keeper, buf, n ) )
    {
    spare_request( s );
    return 0;
    }
  snprintf( dir, sizeof dir, "%s/tmp", s->dir );
  asp_dir_make( dir );
  return snprintf( buf, n, "%s/%d_%d.part", dir, (int)getpid(), serial++ ) < (int)n ? 0 : -1;
  }

// name the point seq of the log as a mix
int asp_mix_name( AspStore *s, const char *name, int64_t seq )
  {
  sqlite3_stmt *q;

  quiet( s );
  sqlite3_prepare_v2( s->db, "insert or replace into mixes values(?,?)", -1, &q, NULL );
  sqlite3_bind_text( q, 1, name, -1, SQLITE_STATIC );
  sqlite3_bind_int64( q, 2, seq );
  int rc = sqlite3_step( q );
  sqlite3_finalize( q );
  if( rc != SQLITE_DONE )
    return -1;
  char args[300];
  snprintf( args, sizeof args, "{\"name\":\"%.200s\",\"seq\":%lld}", name, (long long)seq );
  return asp_log( s, "aspace", "mix_named", args, -1 ) < 0 ? -1 : 0;
  }

// the seq of a named mix, or -1
int64_t asp_mix_seq( AspStore *s, const char *name )
  {
  sqlite3_stmt *q;
  int64_t v = -1;

  quiet( s );
  sqlite3_prepare_v2( s->db, "select seq from mixes where name=?", -1, &q, NULL );
  sqlite3_bind_text( q, 1, name, -1, SQLITE_STATIC );
  if( sqlite3_step( q ) == SQLITE_ROW )
    v = sqlite3_column_int64( q, 0 );
  sqlite3_finalize( q );
  return v;
  }

/* --- replay --- */
typedef struct
  {
  int64_t id;
  char *state;
  } Ent;

typedef struct
  {
  Ent *e;
  int n, cap;
  } Map;

// set the state held for a take, adding it if new
static void map_set( Map *m, int64_t id, const char *state )
  {
  for( int i = 0; i < m->n; i++ )
    if( m->e[i].id == id )
      {
      free( m->e[i].state );
      m->e[i].state = strdup( state );
      return;
      }
  if( m->n == m->cap )
    {
    m->cap = m->cap ? m->cap * 2 : 64;
    m->e = realloc( m->e, m->cap * sizeof *m->e );
    }
  m->e[m->n].id = id;
  m->e[m->n].state = strdup( state );
  m->n++;
  }

// empty the map, keeping its array
static void map_clear( Map *m )
  {
  for( int i = 0; i < m->n; i++ )
    free( m->e[i].state );
  m->n = 0;
  }

// replay take states up to event upto into m, following reverts
static int fold_into( AspStore *s, int64_t upto, Map *m, int depth )
  {
  sqlite3_stmt *q;
  if( depth > 1000 )
    return -1;
  if( sqlite3_prepare_v2(
          s->db,
          "select seq,type,json_extract(args_json,'$.take'),json_extract(args_json,'$.state'),"
          "json_extract(args_json,'$.to') from log where seq<=? and type in ('take_state','revert') order by seq",
          -1, &q, NULL ) )
    return -1;
  sqlite3_bind_int64( q, 1, upto );

  int rc = 0;
  while( sqlite3_step( q ) == SQLITE_ROW )
    {
    int64_t seq = sqlite3_column_int64( q, 0 );
    if( ! strcmp( (const char *)sqlite3_column_text( q, 1 ), "revert" ) )
      {
      int64_t to = sqlite3_column_int64( q, 4 );
      if( to >= seq )
        {
        rc = -1;
        break;
        }
      map_clear( m );
      if( fold_into( s, to, m, depth + 1 ) )
        {
        rc = -1;
        break;
        }
      }
    else if( sqlite3_column_type( q, 3 ) != SQLITE_NULL )
      map_set( m, sqlite3_column_int64( q, 2 ), (const char *)sqlite3_column_text( q, 3 ) );
    }

  sqlite3_finalize( q );
  return rc;
  }

// order map entries by take id
static int ent_cmp( const void *a, const void *b )
  {
  int64_t x = ( (const Ent *)a )->id, y = ( (const Ent *)b )->id;
  return x < y ? -1 : x > y;
  }

// give cb the state of every take as of event upto (-1: now), in order of id
int asp_fold( AspStore *s, int64_t upto, AspStateCb cb, void *user )
  {
  Map m = { 0 };

  quiet( s );
  if( upto < 0 )
    upto = newest( s );
  int rc = fold_into( s, upto, &m, 0 );
  if( ! rc )
    {
    if( m.n )
      qsort( m.e, m.n, sizeof *m.e, ent_cmp );
    for( int i = 0; i < m.n; i++ )
      cb( m.e[i].id, m.e[i].state, user );
    }
  map_clear( &m );
  free( m.e );
  return rc;
  }

// log a return to an earlier event; nothing is removed from the log
int64_t asp_revert( AspStore *s, int64_t to_seq, const char *actor )
  {
  char args[64];

  quiet( s );
  int64_t last = s->seq = newest( s );
  if( to_seq < 0 || to_seq > last )
    return -1;
  snprintf( args, sizeof args, "{\"to\":%lld}", (long long)to_seq );
  return asp_log( s, actor, "revert", args, -1 );
  }

// give cb, or cbw with wall time, every event after the given seq, as this connection sees them; returns the last seq
static int64_t log_read( sqlite3 *db, int64_t after, AspLogCb cb, AspLogCbW cbw, void *user )
  {
  sqlite3_stmt *q;
  int64_t last = after;

  if( sqlite3_prepare_v2( db,
                          "select seq,coalesce(tick,-1),wall,actor,type,args_json from log where seq>? order by seq",
                          -1, &q, NULL ) )
    return after;
  sqlite3_bind_int64( q, 1, after );

  while( sqlite3_step( q ) == SQLITE_ROW )
    {
    int64_t tick = sqlite3_column_int64( q, 1 );
    const char *actor = (const char *)sqlite3_column_text( q, 3 );
    const char *type = (const char *)sqlite3_column_text( q, 4 );
    const char *args = (const char *)sqlite3_column_text( q, 5 );

    last = sqlite3_column_int64( q, 0 );
    if( cbw )
      cbw( last, tick, sqlite3_column_double( q, 2 ), actor, type, args, user );
    else
      cb( last, tick, actor, type, args, user );
    }
  sqlite3_finalize( q );
  return last;
  }

// every event after the given seq, with wall time; returns the last seq
int64_t asp_log_since_w( AspStore *s, int64_t after, AspLogCbW cb, void *user )
  {
  quiet( s );
  return log_read( s->db, after, NULL, cb, user );
  }

// the same, without the wall time
int64_t asp_log_since( AspStore *s, int64_t after, AspLogCb cb, void *user )
  {
  quiet( s );
  return log_read( s->db, after, cb, NULL, user );
  }

// the same, but only what the scribe has written so far: it does not wait
int64_t asp_log_new( AspStore *s, int64_t after, AspLogCb cb, void *user )
  {
  return log_read( reading( s ), after, cb, NULL, user );
  }

// the session's descriptor JSON, in a static buffer
const char *asp_descriptor( AspStore *s )
  {
  static char buf[2048];
  sqlite3_stmt *q;
  buf[0] = 0;
  sqlite3_prepare_v2( reading( s ), "select descriptor_json from session limit 1", -1, &q, NULL );
  if( sqlite3_step( q ) == SQLITE_ROW )
    snprintf( buf, sizeof buf, "%s", (const char *)sqlite3_column_text( q, 0 ) );
  sqlite3_finalize( q );
  return buf;
  }
