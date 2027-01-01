/* a5keep: the store of a5tream. what it does, and the layout on disk, are in include/a5keep.h.

   one thread does all writing. put and low copy their blocks into a ring and return. the writer takes them one at a
   time, writes the samples, and keeps the new row (level and crc) in memory only. about once a second it flushes the
   samples, and only then writes the rows and flushes those.

   locks, always taken in this order:
     reg   the list of runs while one is being found, read or made
     io    the sample files, so that a reader never sees a block half written
     m     the ring, the rows and the counts. never held while the disk is waited for: put and low never wait for it */
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "a5keep.h"
#include "aspchip.h"
#include "plat.h"

#define FRAMES ( A5K_BLOCK * A5K_CH ) /* samples in a block */
#define PAGE 4096 /* rows in a page of memory */
#define PAGES 8192 /* so a run holds 2^25 blocks, 31 hours */
#define MOST_BLOCKS ( (uint32_t)PAGE * PAGES )
#define PATH 1024
#define FLUSH_SECONDS 1

/* a row as it is in memory. lev is the level + 1, 0 for never received, as on disk */
typedef struct
  {
  uint32_t crc;
  uint8_t lev, dirty;
  } Row;

/* one page of rows */
typedef struct
  {
  Row row[PAGE];
  int dirty; /* some row here is not on the disk yet */
  } Page;

struct A5KeepRun
  {
  A5Keep *k;
  A5KeepRun *next;
  A5KeepName name;
  int pcm_fd, map_fd;
  Page *page[PAGES];
  uint32_t top, whole, part, blocks; /* top: one past the last block held. blocks: of a closed run */
  int closed, head_dirty;
  uint32_t begun, begun_high;
  };

/* one block waiting for the writer. from is -1 for a put */
typedef struct
  {
  A5KeepRun *r;
  uint32_t block, crc;
  int from, level;
  int32_t pcm[FRAMES];
  } Slot;

struct A5Keep
  {
  char dir[PATH];
  int lock_fd;
  pthread_mutex_t reg, io, m;
  pthread_cond_t work, progress;
  pthread_t writer;
  A5KeepRun *runs;
  Slot *ring;
  uint64_t cap, queued, done; /* blocks ever queued and ever dealt with */
  uint64_t want, upto, flushed; /* flushes asked for, what the last asked for must hold, and flushes done */
  int dirty, stop;
  struct timespec due;
  A5KeepFault fault;
  };

/* clear the low `level` bits of n samples */
static void mask( int32_t *to, const int32_t *from, int n, int level )
  {
  uint32_t keep = level >= 32 ? 0 : ~0u << level;

  for( int i = 0; i < n; i++ )
    to[i] = (int32_t)( (uint32_t)from[i] & keep );
  }

/* one block as little endian bytes */
static void to_bytes( unsigned char *b, const int32_t *pcm )
  {
  for( int i = 0; i < FRAMES; i++ )
    asp_st32( b + 4 * i, (uint32_t)pcm[i] );
  }

/* crc32 of one block as it is at a level */
uint32_t a5keep_crc( const int32_t *pcm, int level )
  {
  int32_t s[FRAMES];
  unsigned char b[A5K_BYTES];

  mask( s, pcm, FRAMES, level );
  to_bytes( b, s );

  return asp_crc32( 0, b, sizeof b );
  }

/* write all of it at a place. 0 ok, -1 with errno */
static int write_at( int fd, const void *buf, size_t n, off_t at )
  {
  const unsigned char *p = buf;

  while( n )
    {
    ssize_t w = pwrite( fd, p, n, at );

    if( w < 0 && errno == EINTR )
      continue;

    if( w <= 0 )
      return -1;

    p += w;
    n -= (size_t)w;
    at += w;
    }

  return 0;
  }

/* read up to n bytes at a place; what is past the end of the file reads as 0. 0 ok, -1 with errno */
static int read_at( int fd, void *buf, size_t n, off_t at )
  {
  unsigned char *p = buf;

  while( n )
    {
    ssize_t got = pread( fd, p, n, at );

    if( got < 0 && errno == EINTR )
      continue;

    if( got < 0 )
      return -1;

    if( got == 0 )
      {
      memset( p, 0, n );
      return 0;
      }

    p += got;
    n -= (size_t)got;
    at += got;
    }

  return 0;
  }

/* flush a directory, so that a file just made in it is there after a power cut */
static int flush_dir( const char *path )
  {
  int fd = open( path, O_RDONLY | O_DIRECTORY | O_CLOEXEC );

  if( fd < 0 )
    return -1;

  int rc = fsync( fd );
  close( fd );

  return rc;
  }

/* make a directory if it is not there, and flush the one it is in */
static int make_dir( const char *path )
  {
  char up[PATH + 40];

  if( mkdir( path, 0777 ) )
    return errno == EEXIST ? 0 : -1;

  snprintf( up, sizeof up, "%s", path );
  char *slash = strrchr( up, '/' );

  if( ! slash )
    strcpy( up, "." );
  else if( slash == up )
    up[1] = 0;
  else
    *slash = 0;

  return flush_dir( up );
  }

/* note a disk fault, and how many blocks it lost */
static void fault( A5Keep *k, int err, int64_t lost )
  {
  pthread_mutex_lock( &k->m );
  k->fault.fault = err ? err : EIO;
  k->fault.dropped += lost;
  pthread_mutex_unlock( &k->m );
  }

/* the row of a block, or NULL if none of its page was ever held. m is held */
static Row *row_of( A5KeepRun *r, uint32_t block )
  {
  Page *p = r->page[block / PAGE];

  return p ? &p->row[block % PAGE] : NULL;
  }

/* level + 1 of a block, 0 if never received. m is held */
static int lev_of( A5KeepRun *r, uint32_t block )
  {
  Row *w = row_of( r, block );

  return w ? w->lev : 0;
  }

/* count a row in (by 1) or out (by -1) of the totals. m is held */
static void tally( A5KeepRun *r, int lev, int by )
  {
  if( lev == 1 )
    r->whole += (uint32_t)by;
  else if( lev > 1 )
    r->part += (uint32_t)by;
  }

/* set a row, whose page is there. m is held */
static void set_row( A5KeepRun *r, uint32_t block, int lev, uint32_t crc, int dirty )
  {
  Row *w = row_of( r, block );

  tally( r, w->lev, -1 );
  tally( r, lev, 1 );

  w->lev = (uint8_t)lev;
  w->crc = crc;
  w->dirty = (uint8_t)dirty;

  if( dirty )
    r->page[block / PAGE]->dirty = 1;

  if( lev && block >= r->top )
    r->top = block + 1;
  }

/* make the page of a block if it is not there. only the writer, or the thread reading a run in, calls this */
static int need_page( A5KeepRun *r, uint32_t block )
  {
  if( r->page[block / PAGE] )
    return 0;

  Page *p = calloc( 1, sizeof *p );

  if( ! p )
    return -1;

  pthread_mutex_lock( &r->k->m );
  r->page[block / PAGE] = p;
  pthread_mutex_unlock( &r->k->m );

  return 0;
  }

/* something is not on the disk yet: flush it in a second. m is held */
static void set_dirty( A5Keep *k )
  {
  if( k->dirty )
    return;

  k->dirty = 1;
  clock_gettime( CLOCK_MONOTONIC, &k->due );
  k->due.tv_sec += FLUSH_SECONDS;
  }

/* read a block of samples from the file */
static int load_block( A5KeepRun *r, uint32_t block, int32_t *pcm )
  {
  unsigned char b[A5K_BYTES];

  if( read_at( r->pcm_fd, b, sizeof b, (off_t)block * A5K_BYTES ) )
    return -1;

  for( int i = 0; i < FRAMES; i++ )
    pcm[i] = (int32_t)asp_ld32( b + 4 * i );

  return 0;
  }

/* deal with one block from the ring */
static void apply( A5Keep *k, Slot *s )
  {
  A5KeepRun *r = s->r;
  int32_t pcm[FRAMES], old[FRAMES];
  unsigned char b[A5K_BYTES];

  if( need_page( r, s->block ) )
    {
    fault( k, ENOMEM, 1 );
    return;
    }

  pthread_mutex_lock( &k->io );
  pthread_mutex_lock( &k->m );

  int past = r->closed && s->block >= r->blocks;
  int lev = lev_of( r, s->block );
  uint32_t was = row_of( r, s->block )->crc;

  pthread_mutex_unlock( &k->m );

  if( s->from < 0 )
    {
    /* a put: only what is better than the held block */
    if( past || ( lev && s->level >= lev - 1 ) )
      goto out;

    mask( pcm, s->pcm, FRAMES, s->level );
    }
  else
    {
    /* missing bits: the block must be held at just that level, and be sound, and come out right */
    if( past || lev != s->from + 1 )
      goto bad;

    if( load_block( r, s->block, old ) )
      {
      fault( k, errno, 1 );
      goto out;
      }

    mask( old, old, FRAMES, s->from );

    if( a5keep_crc( old, s->from ) != was )
      {
      pthread_mutex_lock( &k->m );
      set_row( r, s->block, 0, 0, 0 );
      pthread_mutex_unlock( &k->m );
      goto bad;
      }

    uint32_t give = ( ( 1u << s->from ) - 1 ) & ~( ( 1u << s->level ) - 1 );

    for( int i = 0; i < FRAMES; i++ )
      pcm[i] = (int32_t)( (uint32_t)old[i] | ( (uint32_t)s->pcm[i] & give ) );

    if( a5keep_crc( pcm, s->level ) != s->crc )
      goto bad;
    }

  to_bytes( b, pcm );

  if( write_at( r->pcm_fd, b, sizeof b, (off_t)s->block * A5K_BYTES ) )
    {
    fault( k, errno, 1 );
    goto out;
    }

  pthread_mutex_lock( &k->m );

  if( ! ( r->closed && s->block >= r->blocks ) )
    {
    set_row( r, s->block, s->level + 1, asp_crc32( 0, b, sizeof b ), 1 );
    set_dirty( k );
    }

  pthread_mutex_unlock( &k->m );

out:
  pthread_mutex_unlock( &k->io );
  return;

bad:
  pthread_mutex_lock( &k->m );
  k->fault.bad++;
  pthread_mutex_unlock( &k->m );
  pthread_mutex_unlock( &k->io );
  }

/* the samples of this page could not be flushed: nothing says they will ever be on the disk, so their rows are given
   up. the rows on the disk stay as they were */
static void give_up( A5KeepRun *r, int pg, int err )
  {
  A5Keep *k = r->k;
  int64_t lost = 0;

  pthread_mutex_lock( &k->m );

  for( int i = 0; i < PAGE; i++ )
    if( r->page[pg]->row[i].dirty )
      {
      set_row( r, (uint32_t)pg * PAGE + (uint32_t)i, 0, 0, 0 );
      lost++;
      }

  r->page[pg]->dirty = 0;
  pthread_mutex_unlock( &k->m );
  fault( k, err, lost );
  }

/* write the dirty rows of a page. 0 ok, -1 with errno */
static int write_rows( A5KeepRun *r, int pg )
  {
  A5Keep *k = r->k;
  unsigned char b[PAGE * A5K_ROW];
  int i = 0;

  while( i < PAGE )
    {
    int n = 0;

    pthread_mutex_lock( &k->m );

    while( i < PAGE && ! r->page[pg]->row[i].dirty )
      i++;

    int first = i;

    while( i < PAGE && r->page[pg]->row[i].dirty )
      {
      asp_st32( b + n * A5K_ROW, r->page[pg]->row[i].lev );
      asp_st32( b + n * A5K_ROW + 4, r->page[pg]->row[i].crc );
      n++;
      i++;
      }

    pthread_mutex_unlock( &k->m );

    off_t at = A5K_HEAD + ( (off_t)pg * PAGE + first ) * A5K_ROW;

    if( n && write_at( r->map_fd, b, (size_t)n * A5K_ROW, at ) )
      return -1;
    }

  return 0;
  }

/* the head of a run's map, from what is known of it */
static void pack_head( A5KeepRun *r, unsigned char h[A5K_HEAD], uint32_t blocks, int closed )
  {
  memset( h, 0, A5K_HEAD );
  memcpy( h, "a5keep\0\1", 8 );
  memcpy( h + 8, r->name.who, 16 );
  memcpy( h + 24, r->name.run, 8 );
  asp_st32( h + 32, 48000 );
  asp_st32( h + 36, A5K_CH );
  asp_st32( h + 40, A5K_BLOCK );
  asp_st32( h + 44, blocks );
  asp_st32( h + 48, (uint32_t)closed );
  asp_st32( h + 52, r->begun );
  asp_st32( h + 56, r->begun_high );
  asp_st32( h + 60, asp_crc32( 0, h, 60 ) );
  }

/* the rows of a page are on the disk */
static void mark_clean( A5KeepRun *r, int pg )
  {
  pthread_mutex_lock( &r->k->m );

  for( int i = 0; i < PAGE; i++ )
    r->page[pg]->row[i].dirty = 0;

  r->page[pg]->dirty = 0;
  pthread_mutex_unlock( &r->k->m );
  }

/* put one run on the disk: samples, then rows, then the head if the run was closed */
static void flush_run( A5KeepRun *r )
  {
  A5Keep *k = r->k;
  uint8_t was[PAGES];
  int any = 0;

  pthread_mutex_lock( &k->m );

  for( int pg = 0; pg < PAGES; pg++ )
    {
    was[pg] = r->page[pg] && r->page[pg]->dirty;
    any |= was[pg];
    }

  int head = r->head_dirty;
  uint32_t blocks = r->blocks;
  int closed = r->closed;

  r->head_dirty = 0;
  pthread_mutex_unlock( &k->m );

  if( any && fdatasync( r->pcm_fd ) )
    {
    int err = errno;

    for( int pg = 0; pg < PAGES; pg++ )
      if( was[pg] )
        give_up( r, pg, err );

    any = 0;
    }

  if( any )
    {
    int err = 0;

    /* the rows are written while still marked, and unmarked only when the map is flushed */
    for( int pg = 0; pg < PAGES && ! err; pg++ )
      if( was[pg] && write_rows( r, pg ) )
        err = errno;

    if( ! err && fdatasync( r->map_fd ) )
      err = errno;

    for( int pg = 0; pg < PAGES && ! err; pg++ )
      if( was[pg] )
        mark_clean( r, pg );

    /* not flushed: they stay marked, and are written again next time */
    if( err )
      {
      fault( k, err, 0 );
      pthread_mutex_lock( &k->m );
      set_dirty( k );
      pthread_mutex_unlock( &k->m );
      }
    }

  if( head )
    {
    unsigned char h[A5K_HEAD];

    pack_head( r, h, blocks, closed );

    if( write_at( r->map_fd, h, sizeof h, 0 ) || fdatasync( r->map_fd ) )
      {
      fault( k, errno, 0 );
      pthread_mutex_lock( &k->m );
      r->head_dirty = 1;
      set_dirty( k );
      pthread_mutex_unlock( &k->m );
      }
    }
  }

/* is it time yet? */
static int is_due( const struct timespec *due )
  {
  struct timespec now;

  clock_gettime( CLOCK_MONOTONIC, &now );

  return now.tv_sec > due->tv_sec || ( now.tv_sec == due->tv_sec && now.tv_nsec >= due->tv_nsec );
  }

/* the thread that writes: blocks as they come, and a flush when one is due or asked for */
static void *writer( void *arg )
  {
  A5Keep *k = arg;

  pthread_mutex_lock( &k->m );

  for( ;; )
    {
    int last = k->stop && k->done == k->queued;
    int asked = k->want != k->flushed && k->done >= k->upto;

    if( last || asked || ( k->dirty && is_due( &k->due ) ) )
      {
      uint64_t want = asked || last ? k->want : k->flushed;
      A5KeepRun *r = k->runs;

      k->dirty = 0;
      pthread_mutex_unlock( &k->m );

      for( ; r; r = r->next )
        flush_run( r );

      pthread_mutex_lock( &k->m );
      k->flushed = want;
      pthread_cond_broadcast( &k->progress );

      if( last )
        break;

      continue;
      }

    if( k->done < k->queued )
      {
      Slot *s = &k->ring[k->done % k->cap];

      pthread_mutex_unlock( &k->m );
      apply( k, s );
      pthread_mutex_lock( &k->m );

      k->done++;
      pthread_cond_broadcast( &k->progress );
      continue;
      }

    if( k->dirty )
      pthread_cond_timedwait( &k->work, &k->m, &k->due );
    else
      pthread_cond_wait( &k->work, &k->m );
    }

  pthread_mutex_unlock( &k->m );

  return NULL;
  }

/* open the store and start its writer */
A5Keep *a5keep_open( const char *dir, int queue )
  {
  char path[PATH];
  int err;

  if( queue < 1 || strlen( dir ) > PATH - 80 )
    {
    errno = EINVAL;
    return NULL;
    }

  A5Keep *k = calloc( 1, sizeof *k );

  if( ! k )
    return NULL;

  k->lock_fd = -1;
  k->cap = (uint64_t)queue;
  k->ring = malloc( (size_t)queue * sizeof *k->ring );
  snprintf( k->dir, sizeof k->dir, "%s", dir );
  snprintf( path, sizeof path, "%s/lock", dir );

  if( ! k->ring || make_dir( dir ) )
    goto fail;

  k->lock_fd = open( path, O_RDWR | O_CREAT | O_CLOEXEC, 0666 );

  if( k->lock_fd < 0 )
    goto fail;

  if( flock( k->lock_fd, LOCK_EX | LOCK_NB ) )
    {
    if( errno == EWOULDBLOCK )
      errno = EBUSY;

    goto fail;
    }

  /* asp_crc32 makes its table on first use, which is not safe from two threads at once: make it now */
  asp_crc32( 0, (const unsigned char *)"", 0 );

  pthread_condattr_t ca;

  pthread_condattr_init( &ca );
  pthread_condattr_setclock( &ca, CLOCK_MONOTONIC );
  pthread_cond_init( &k->work, &ca );
  pthread_cond_init( &k->progress, NULL );
  pthread_condattr_destroy( &ca );
  pthread_mutex_init( &k->reg, NULL );
  pthread_mutex_init( &k->io, NULL );
  pthread_mutex_init( &k->m, NULL );

  if( ( errno = pthread_create( &k->writer, NULL, writer, k ) ) )
    goto fail;

  return k;

fail:
  err = errno;

  if( k->lock_fd >= 0 )
    close( k->lock_fd );

  free( k->ring );
  free( k );
  errno = err;

  return NULL;
  }

/* free a run and close its files */
static void free_run( A5KeepRun *r )
  {
  if( r->pcm_fd >= 0 )
    close( r->pcm_fd );

  if( r->map_fd >= 0 )
    close( r->map_fd );

  for( int pg = 0; pg < PAGES; pg++ )
    free( r->page[pg] );

  free( r );
  }

/* write and flush all that waits, and close */
void a5keep_close( A5Keep *k )
  {
  if( ! k )
    return;

  pthread_mutex_lock( &k->m );
  k->stop = 1;
  pthread_cond_signal( &k->work );
  pthread_mutex_unlock( &k->m );
  pthread_join( k->writer, NULL );

  while( k->runs )
    {
    A5KeepRun *r = k->runs;

    k->runs = r->next;
    free_run( r );
    }

  pthread_cond_destroy( &k->work );
  pthread_cond_destroy( &k->progress );
  pthread_mutex_destroy( &k->reg );
  pthread_mutex_destroy( &k->io );
  pthread_mutex_destroy( &k->m );
  close( k->lock_fd );
  free( k->ring );
  free( k );
  }

/* bytes as small hex */
static void to_hex( char *out, const unsigned char *b, int n )
  {
  for( int i = 0; i < n; i++ )
    sprintf( out + 2 * i, "%02x", b[i] );
  }

/* small hex back to bytes. the text must be just 2 n digits. 0 ok */
static int from_hex( unsigned char *b, const char *s, int n )
  {
  for( int i = 0; i < 2 * n; i++ )
    {
    const char *digits = "0123456789abcdef";
    const char *d = s[i] ? strchr( digits, s[i] ) : NULL;

    if( ! d )
      return -1;

    b[i / 2] = (unsigned char)( i & 1 ? b[i / 2] | ( d - digits ) : ( d - digits ) << 4 );
    }

  return 0;
  }

/* the names of the runs on disk */
int a5keep_runs( A5Keep *k, A5KeepName *list, int most )
  {
  DIR *top = opendir( k->dir );
  struct dirent *e, *f;
  int found = 0;

  if( ! top )
    return 0;

  while( ( e = readdir( top ) ) )
    {
    A5KeepName name;
    char path[PATH + 40];

    if( strlen( e->d_name ) != 32 || from_hex( name.who, e->d_name, 16 ) )
      continue;

    snprintf( path, sizeof path, "%s/%.32s", k->dir, e->d_name );
    DIR *who = opendir( path );

    if( ! who )
      continue;

    while( ( f = readdir( who ) ) )
      {
      if( strlen( f->d_name ) != 20 || strcmp( f->d_name + 16, ".map" ) || from_hex( name.run, f->d_name, 8 ) )
        continue;

      if( found < most )
        list[found] = name;

      found++;
      }

    closedir( who );
    }

  closedir( top );

  return found;
  }

/* read the rows of a run, and keep those whose sound is as they say. only a run that was cut off is checked here */
static int load_rows( A5KeepRun *r )
  {
  unsigned char b[PAGE * A5K_ROW];
  int32_t pcm[FRAMES];
  struct stat st;

  if( fstat( r->map_fd, &st ) )
    return -1;

  int64_t rows = st.st_size > A5K_HEAD ? ( st.st_size - A5K_HEAD ) / A5K_ROW : 0;

  if( rows > MOST_BLOCKS )
    rows = MOST_BLOCKS;

  if( r->closed && rows > r->blocks )
    rows = r->blocks;

  for( int64_t at = 0; at < rows; at += PAGE )
    {
    int n = rows - at > PAGE ? PAGE : (int)( rows - at );

    if( read_at( r->map_fd, b, (size_t)n * A5K_ROW, A5K_HEAD + at * A5K_ROW ) )
      return -1;

    for( int i = 0; i < n; i++ )
      {
      uint32_t lev = asp_ld32( b + i * A5K_ROW ), crc = asp_ld32( b + i * A5K_ROW + 4 );
      uint32_t block = (uint32_t)( at + i );

      if( lev < 1 || lev > A5K_NONE )
        continue;

      /* a closed run is trusted here, and checked block by block when it is read: a long store would be slow to open */
      if( ! r->closed )
        {
        if( load_block( r, block, pcm ) )
          return -1;

        if( a5keep_crc( pcm, (int)lev - 1 ) != crc )
          continue;
        }

      if( need_page( r, block ) )
        return -1;

      pthread_mutex_lock( &r->k->m );
      set_row( r, block, (int)lev, crc, 0 );
      pthread_mutex_unlock( &r->k->m );
      }
    }

  return 0;
  }

/* open or make the two files of a run, and read what they hold. reg is held */
static A5KeepRun *read_run( A5Keep *k, const A5KeepName *name, int make )
  {
  char who[33], run[17], dir[PATH + 40], pcm[PATH + 72], map[PATH + 72];
  unsigned char h[A5K_HEAD], good[A5K_HEAD];
  int err;

  to_hex( who, name->who, 16 );
  to_hex( run, name->run, 8 );
  snprintf( dir, sizeof dir, "%s/%s", k->dir, who );
  snprintf( pcm, sizeof pcm, "%s/%s.s32", dir, run );
  snprintf( map, sizeof map, "%s/%s.map", dir, run );

  int there = access( map, F_OK ) == 0;

  if( ! there && ! make )
    {
    errno = ENOENT;
    return NULL;
    }

  A5KeepRun *r = calloc( 1, sizeof *r );

  if( ! r )
    return NULL;

  r->k = k;
  r->name = *name;
  r->pcm_fd = r->map_fd = -1;

  if( make_dir( dir ) )
    goto fail;

  r->pcm_fd = open( pcm, O_RDWR | O_CREAT | O_CLOEXEC, 0666 );
  r->map_fd = open( map, O_RDWR | O_CREAT | O_CLOEXEC, 0666 );

  if( r->pcm_fd < 0 || r->map_fd < 0 || read_at( r->map_fd, h, sizeof h, 0 ) )
    goto fail;

  if( there && asp_crc32( 0, h, 60 ) == asp_ld32( h + 60 ) )
    {
    /* a head that is whole but not ours, or of another version, is left alone */
    if( memcmp( h, "a5keep\0\1", 8 ) || memcmp( h + 8, name->who, 16 ) || memcmp( h + 24, name->run, 8 ) ||
        asp_ld32( h + 36 ) != A5K_CH || asp_ld32( h + 40 ) != A5K_BLOCK )
      {
      errno = EINVAL;
      goto fail;
      }

    r->blocks = asp_ld32( h + 44 );
    r->closed = asp_ld32( h + 48 ) == 1;
    r->begun = asp_ld32( h + 52 );
    r->begun_high = asp_ld32( h + 56 );
    }
  else
    {
    /* new, or cut off while the head was written: the rows stand by themselves, so the run is open */
    uint64_t now = (uint64_t)time( NULL );

    r->begun = (uint32_t)now;
    r->begun_high = (uint32_t)( now >> 32 );
    pack_head( r, good, 0, 0 );

    if( write_at( r->map_fd, good, sizeof good, 0 ) || fdatasync( r->map_fd ) || flush_dir( dir ) )
      goto fail;
    }

  if( load_rows( r ) )
    goto fail;

  return r;

fail:
  err = errno;
  free_run( r );
  errno = err;

  return NULL;
  }

/* find a run, or read it in, or make it */
A5KeepRun *a5keep_run( A5Keep *k, const A5KeepName *name, int make )
  {
  pthread_mutex_lock( &k->reg );
  A5KeepRun *r = k->runs;

  while( r && memcmp( &r->name, name, sizeof *name ) )
    r = r->next;

  if( ! r && ( r = read_run( k, name, make ) ) )
    {
    pthread_mutex_lock( &k->m );
    r->next = k->runs;
    k->runs = r;
    pthread_mutex_unlock( &k->m );
    }

  int err = errno;

  pthread_mutex_unlock( &k->reg );
  errno = err;

  return r;
  }

/* copy n blocks into the ring. nothing here waits for the disk */
static int queue( A5KeepRun *r, uint32_t first, int n, int from, int level, const int32_t *pcm, const uint32_t *crc )
  {
  A5Keep *k = r->k;

  if( n < 1 || n > A5K_MOST || first >= MOST_BLOCKS || (uint32_t)n > MOST_BLOCKS - first )
    return -1;

  pthread_mutex_lock( &k->m );

  if( r->closed && first + (uint32_t)n > r->blocks )
    {
    pthread_mutex_unlock( &k->m );
    return -1;
    }

  if( k->queued - k->done + (uint64_t)n > k->cap )
    {
    k->fault.dropped += n;
    pthread_mutex_unlock( &k->m );
    return -1;
    }

  for( int i = 0; i < n; i++ )
    {
    Slot *s = &k->ring[k->queued % k->cap];

    s->r = r;
    s->block = first + (uint32_t)i;
    s->from = from;
    s->level = level;
    s->crc = crc ? crc[i] : 0;
    memcpy( s->pcm, pcm + (size_t)i * FRAMES, sizeof s->pcm );
    k->queued++;
    }

  pthread_cond_signal( &k->work );
  pthread_mutex_unlock( &k->m );

  return 0;
  }

/* queue sound whose low `level` bits are missing */
int a5keep_put( A5KeepRun *r, uint32_t first, int n, int level, const int32_t *pcm )
  {
  if( level < 0 || level >= A5K_NONE )
    return -1;

  return queue( r, first, n, -1, level, pcm, NULL );
  }

/* queue missing bits */
int a5keep_low( A5KeepRun *r, uint32_t first, int n, int from, int to, const int32_t *pcm, const uint32_t *crc )
  {
  if( to < 0 || from >= A5K_NONE || to >= from || ! crc )
    return -1;

  return queue( r, first, n, from, to, pcm, crc );
  }

/* wait until the writer has dealt with all that is queued now. m is held */
static void wait_for_queue( A5Keep *k )
  {
  uint64_t upto = k->queued;

  while( k->done < upto )
    pthread_cond_wait( &k->progress, &k->m );
  }

/* read n blocks, each checked against its row */
int a5keep_get( A5KeepRun *r, uint32_t first, int n, int32_t *pcm, int *level, uint32_t *crc )
  {
  A5Keep *k = r->k;
  int rc = 0;

  pthread_mutex_lock( &k->m );
  wait_for_queue( k );
  pthread_mutex_unlock( &k->m );

  for( int i = 0; i < n; i++ )
    {
    uint32_t block = first + (uint32_t)i, sum = 0;
    int32_t *out = pcm + (size_t)i * FRAMES;
    int lev = 0;

    pthread_mutex_lock( &k->io );
    pthread_mutex_lock( &k->m );

    if( block >= first && block < MOST_BLOCKS && ( lev = lev_of( r, block ) ) )
      sum = row_of( r, block )->crc;

    pthread_mutex_unlock( &k->m );

    if( lev && load_block( r, block, out ) )
      {
      fault( k, errno, 0 );
      rc = -1;
      lev = 0;
      }
    else if( lev )
      {
      mask( out, out, FRAMES, lev - 1 );

      /* the sound is not what the row says: the block was never received */
      if( a5keep_crc( out, lev - 1 ) != sum )
        {
        pthread_mutex_lock( &k->m );
        set_row( r, block, 0, 0, 0 );
        pthread_mutex_unlock( &k->m );
        lev = 0;
        }
      }

    pthread_mutex_unlock( &k->io );

    if( ! lev )
      {
      memset( out, 0, A5K_BYTES );
      sum = 0;
      }

    if( level )
      level[i] = lev ? lev - 1 : A5K_NONE;

    if( crc )
      crc[i] = sum;
    }

  return rc;
  }

/* add blocks of one level to the spans. returns the spans so far, or -1 if there is no room for another */
static int add_span( A5KeepSpan *list, int most, int found, uint32_t first, uint32_t n, int level )
  {
  if( found && list[found - 1].level == level && list[found - 1].first + list[found - 1].n == first )
    {
    list[found - 1].n += n;
    return found;
    }

  if( found == most )
    return -1;

  list[found].first = first;
  list[found].n = n;
  list[found].level = level;

  return found + 1;
  }

/* what is missing before `end`, as spans of equal level */
int a5keep_lacks( A5KeepRun *r, uint32_t first, uint32_t end, A5KeepSpan *list, int most )
  {
  A5Keep *k = r->k;
  int found = 0;
  uint32_t at = first;

  pthread_mutex_lock( &k->m );

  if( r->closed && end > r->blocks )
    end = r->blocks;

  while( at < end && at < r->top )
    {
    int lev = lev_of( r, at );

    if( lev != 1 )
      {
      int next = add_span( list, most, found, at, 1, lev ? lev - 1 : A5K_NONE );

      if( next < 0 )
        break;

      found = next;
      }

    at++;

    /* a long run is looked through in pieces, so that put is not kept waiting */
    if( at % PAGE == 0 )
      {
      pthread_mutex_unlock( &k->m );
      pthread_mutex_lock( &k->m );
      }
    }

  /* past the last block held, all is missing */
  if( at < end && at >= r->top )
    {
    int next = add_span( list, most, found, at, end - at, A5K_NONE );

    if( next >= 0 )
      found = next;
    }

  pthread_mutex_unlock( &k->m );

  return found;
  }

/* the run has ended and has this many blocks */
int a5keep_end( A5KeepRun *r, uint32_t blocks )
  {
  A5Keep *k = r->k;
  int rc = 0;

  if( blocks > MOST_BLOCKS )
    return -1;

  pthread_mutex_lock( &k->m );

  if( r->closed )
    rc = r->blocks == blocks ? 0 : -1;
  else
    {
    r->closed = 1;
    r->blocks = blocks;
    r->head_dirty = 1;

    /* what was held past the end is not part of the run */
    for( uint32_t b = blocks; b < r->top; b++ )
      if( lev_of( r, b ) )
        set_row( r, b, 0, 0, 0 );

    if( r->top > blocks )
      r->top = blocks;

    set_dirty( k );
    pthread_cond_signal( &k->work );
    }

  pthread_mutex_unlock( &k->m );

  return rc;
  }

/* wait until all queued before this call is on the disk */
int a5keep_sync( A5Keep *k )
  {
  pthread_mutex_lock( &k->m );

  uint64_t mine = ++k->want;

  k->upto = k->queued;
  pthread_cond_signal( &k->work );

  while( k->flushed < mine )
    pthread_cond_wait( &k->progress, &k->m );

  int rc = k->fault.fault ? -1 : 0;

  pthread_mutex_unlock( &k->m );

  return rc;
  }

/* how a run stands */
A5KeepCount a5keep_count( A5KeepRun *r )
  {
  A5KeepCount c;

  pthread_mutex_lock( &r->k->m );

  c.closed = r->closed;
  c.blocks = r->closed ? r->blocks : r->top;
  c.whole = r->whole;
  c.part = r->part;
  c.none = c.blocks - c.whole - c.part;

  pthread_mutex_unlock( &r->k->m );

  return c;
  }

/* what has gone wrong since the store was opened */
A5KeepFault a5keep_fault( A5Keep *k )
  {
  pthread_mutex_lock( &k->m );
  A5KeepFault f = k->fault;
  pthread_mutex_unlock( &k->m );

  return f;
  }
