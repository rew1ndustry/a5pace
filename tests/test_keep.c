/* the store of a5tream: blocks in any order and at any level end as the master, silence is not the same as nothing,
   and what is on the disk stays true through a kill, a cut between the two flushes, and damage. it works in a directory
   of its own */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "a5keep.h"
#include "aspchip.h"
#include "plat.h"

#define FRAMES ( A5K_BLOCK * A5K_CH )
#define BLOCKS 600 /* ten ticks */
#define SILENT 7 /* a block that is real silence */
#define KILLS 60

static int bad;
static char tmp[] = "/tmp/test_keep.XXXXXX";
static int32_t master[BLOCKS][FRAMES];

#define CHECK( c )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( c ) )                                                                                                      \
      {                                                                                                                \
      printf( "FAIL line %d: %s\n", __LINE__, #c );                                                                    \
      bad++;                                                                                                           \
      }                                                                                                                \
    } while( 0 )

static const A5KeepName NAME = { { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 },
                                 { 9, 8, 7, 6, 5, 4, 3, 2 } };

/* the master: loud noise, with one silent block */
static void make_master( void )
  {
  uint32_t x = 12345;

  for( int b = 0; b < BLOCKS; b++ )
    for( int i = 0; i < FRAMES; i++ )
      {
      x ^= x << 13;
      x ^= x >> 17;
      x ^= x << 5;
      master[b][i] = b == SILENT ? 0 : (int32_t)x;
      }
  }

/* a block of the master with its low `level` bits cleared */
static void masked( int32_t *to, int block, int level )
  {
  for( int i = 0; i < FRAMES; i++ )
    to[i] = (int32_t)( (uint32_t)master[block][i] & ( ~0u << level ) );
  }

/* the bits from - 1 down to `to` of a block of the master */
static void low_bits( int32_t *out, int block, int from, int to )
  {
  uint32_t give = ( ( 1u << from ) - 1 ) & ~( ( 1u << to ) - 1 );

  for( int i = 0; i < FRAMES; i++ )
    out[i] = (int32_t)( (uint32_t)master[block][i] & give );
  }

/* a directory of its own for one part of the test */
static const char *room( const char *name )
  {
  static char path[256];

  snprintf( path, sizeof path, "%s/%s", tmp, name );

  return path;
  }

/* a file of the run in a room */
static const char *run_file( const char *name, const char *ext )
  {
  static char path[512];

  snprintf( path, sizeof path, "%s/%s/0102030405060708090a0b0c0d0e0f10/0908070605040302.%s", tmp, name, ext );

  return path;
  }

/* put a block of the master at a level */
static int put( A5KeepRun *r, int block, int level )
  {
  return a5keep_put( r, (uint32_t)block, 1, level, master[block] );
  }

/* is the block held at this level, and just as the master at it? */
static int holds( A5KeepRun *r, int block, int level )
  {
  int32_t got[FRAMES], want[FRAMES];
  uint32_t crc;
  int lev;

  if( a5keep_get( r, (uint32_t)block, 1, got, &lev, &crc ) || lev != level )
    return 0;

  if( level == A5K_NONE )
    {
    memset( want, 0, sizeof want );
    return crc == 0 && ! memcmp( got, want, sizeof got );
    }

  masked( want, block, level );

  return crc == a5keep_crc( master[block], level ) && ! memcmp( got, want, sizeof got );
  }

/* 1. any order, twice, at mixed levels: the master in the end */
static void test_order( void )
  {
  A5Keep *k = a5keep_open( room( "order" ), 2000 );
  A5KeepRun *r = a5keep_run( k, &NAME, 1 );
  int order[BLOCKS];

  CHECK( k && r );

  for( int i = 0; i < BLOCKS; i++ )
    order[i] = i;

  for( int i = BLOCKS - 1; i > 0; i-- )
    {
    int j = rand() % ( i + 1 );
    int t = order[i];

    order[i] = order[j];
    order[j] = t;
    }

  for( int i = 0; i < BLOCKS; i++ )
    CHECK( put( r, order[i], order[i] % 3 ? 16 : 0 ) == 0 );

  /* worse blocks never replace better ones */
  for( int i = 0; i < BLOCKS; i++ )
    CHECK( put( r, i, 20 ) == 0 );

  for( int i = 0; i < BLOCKS; i++ )
    CHECK( holds( r, i, i % 3 ? 16 : 0 ) );

  A5KeepCount c = a5keep_count( r );

  CHECK( c.blocks == BLOCKS && c.whole == BLOCKS / 3 && c.part == BLOCKS * 2 / 3 && c.none == 0 && ! c.closed );

  for( int i = BLOCKS - 1; i >= 0; i-- )
    CHECK( put( r, order[i], 0 ) == 0 );

  for( int i = 0; i < BLOCKS; i++ )
    CHECK( holds( r, i, 0 ) );

  A5KeepName list[4];

  CHECK( a5keep_runs( k, list, 4 ) == 1 && ! memcmp( list, &NAME, sizeof NAME ) );
  CHECK( a5keep_fault( k ).dropped == 0 && a5keep_fault( k ).fault == 0 );
  a5keep_close( k );
  }

/* 2. coarse, then the missing bits, in one step and in several; wrong ones change nothing */
static void test_low( void )
  {
  A5Keep *k = a5keep_open( room( "low" ), 100 );
  A5KeepRun *r = a5keep_run( k, &NAME, 1 );
  int32_t low[FRAMES];
  uint32_t crc;

  CHECK( put( r, 0, 16 ) == 0 && put( r, 1, 20 ) == 0 );

  low_bits( low, 0, 16, 0 );
  crc = a5keep_crc( master[0], 0 );
  CHECK( a5keep_low( r, 0, 1, 16, 0, low, &crc ) == 0 );
  CHECK( holds( r, 0, 0 ) );

  int from = 20;
  int steps[] = { 12, 5, 0 };

  for( int s = 0; s < 3; s++ )
    {
    low_bits( low, 1, from, steps[s] );
    crc = a5keep_crc( master[1], steps[s] );
    CHECK( a5keep_low( r, 1, 1, from, steps[s], low, &crc ) == 0 );
    CHECK( holds( r, 1, steps[s] ) );
    from = steps[s];
    }

  /* a wrong level, a wrong crc, a block never received */
  CHECK( put( r, 2, 16 ) == 0 );
  low_bits( low, 2, 12, 0 );
  crc = a5keep_crc( master[2], 0 );
  CHECK( a5keep_low( r, 2, 1, 12, 0, low, &crc ) == 0 );
  low_bits( low, 2, 16, 0 );
  crc ^= 1;
  CHECK( a5keep_low( r, 2, 1, 16, 0, low, &crc ) == 0 );
  CHECK( a5keep_low( r, 3, 1, 16, 0, low, &crc ) == 0 );

  CHECK( holds( r, 2, 16 ) && holds( r, 3, A5K_NONE ) );
  CHECK( a5keep_fault( k ).bad == 3 );

  /* nonsense is refused */
  CHECK( a5keep_low( r, 2, 1, 16, 16, low, &crc ) == -1 );
  CHECK( a5keep_put( r, 2, 1, A5K_NONE, master[2] ) == -1 );
  CHECK( a5keep_put( r, 2, A5K_MOST + 1, 0, master[2] ) == -1 );
  a5keep_close( k );
  }

/* 3. silence that was received, and what never was, also after reopening and after the run has ended */
static void test_silence( void )
  {
  A5Keep *k = a5keep_open( room( "silence" ), 100 );
  A5KeepRun *r = a5keep_run( k, &NAME, 1 );
  A5KeepSpan span[8];

  CHECK( a5keep_run( k, &NAME, 0 ) == r );
  CHECK( put( r, SILENT, 0 ) == 0 && put( r, SILENT + 2, 12 ) == 0 );
  CHECK( a5keep_sync( k ) == 0 );
  a5keep_close( k );

  k = a5keep_open( room( "silence" ), 100 );
  r = a5keep_run( k, &NAME, 0 );
  CHECK( r != NULL );
  CHECK( holds( r, SILENT, 0 ) && holds( r, SILENT + 1, A5K_NONE ) && holds( r, SILENT + 2, 12 ) );

  int n = a5keep_lacks( r, 0, 20, span, 8 );

  CHECK( n == 4 );
  CHECK( span[0].first == 0 && span[0].n == SILENT && span[0].level == A5K_NONE );
  CHECK( span[1].first == SILENT + 1 && span[1].n == 1 && span[1].level == A5K_NONE );
  CHECK( span[2].first == SILENT + 2 && span[2].n == 1 && span[2].level == 12 );
  CHECK( span[3].first == SILENT + 3 && span[3].n == 20 - SILENT - 3 && span[3].level == A5K_NONE );
  CHECK( a5keep_lacks( r, 0, 20, span, 2 ) == 2 );

  CHECK( a5keep_end( r, SILENT + 5 ) == 0 && a5keep_end( r, SILENT + 5 ) == 0 && a5keep_end( r, SILENT + 6 ) == -1 );
  CHECK( put( r, SILENT + 5, 0 ) == -1 && put( r, SILENT + 1, 0 ) == 0 );
  CHECK( holds( r, SILENT + 1, 0 ) );
  a5keep_close( k );

  k = a5keep_open( room( "silence" ), 100 );
  r = a5keep_run( k, &NAME, 0 );

  A5KeepCount c = a5keep_count( r );

  CHECK( c.closed && c.blocks == SILENT + 5 && c.whole == 2 && c.part == 1 && c.none == SILENT + 2 );
  CHECK( a5keep_lacks( r, SILENT + 3, 1000, span, 8 ) == 1 && span[0].n == 2 );

  A5KeepName other = NAME;

  other.run[0] ^= 1;
  CHECK( a5keep_run( k, &other, 0 ) == NULL && errno == ENOENT );
  a5keep_close( k );
  }

/* every row on the disk must be true of the samples on the disk. returns how many rows there are */
static int rows_true( const char *name )
  {
  FILE *map = fopen( run_file( name, "map" ), "rb" );
  FILE *pcm = fopen( run_file( name, "s32" ), "rb" );
  unsigned char row[A5K_ROW], b[A5K_BYTES];
  int rows = 0;

  if( ! map || ! pcm )
    {
    if( map )
      fclose( map );

    return 0;
    }

  fseek( map, A5K_HEAD, SEEK_SET );

  for( int block = 0; fread( row, sizeof row, 1, map ) == 1; block++ )
    {
    int lev = (int)asp_ld32( row ) - 1;
    int32_t got[FRAMES], want[FRAMES];

    if( lev < 0 )
      continue;

    CHECK( block < BLOCKS && lev < A5K_NONE );
    fseek( pcm, (long)block * A5K_BYTES, SEEK_SET );
    CHECK( fread( b, sizeof b, 1, pcm ) == 1 );

    for( int i = 0; i < FRAMES; i++ )
      got[i] = (int32_t)( asp_ld32( b + 4 * i ) & ( ~0u << lev ) );

    masked( want, block, lev );
    CHECK( ! memcmp( got, want, sizeof got ) );
    CHECK( a5keep_crc( got, lev ) == asp_ld32( row + 4 ) );
    rows++;
    }

  fclose( map );
  fclose( pcm );

  return rows;
  }

/* write blocks at random levels until killed */
static void scribble( void )
  {
  A5Keep *k = a5keep_open( room( "kill" ), 500 );
  A5KeepRun *r = k ? a5keep_run( k, &NAME, 1 ) : NULL;

  if( ! r )
    _exit( 1 );

  srand( (unsigned)getpid() );

  for( ;; )
    {
    put( r, rand() % BLOCKS, rand() % 25 );

    if( rand() % 200 == 0 )
      a5keep_sync( k );
    }
  }

/* 4. kill -9 while writing, many times: what is on the disk is true, and the store opens */
static void test_kill( void )
  {
  int most = 0;

  for( int round = 0; round < KILLS; round++ )
    {
    pid_t child = fork();

    if( child == 0 )
      scribble();

    struct timespec t = { 0, ( 1 + rand() % 100 ) * 1000000L };

    nanosleep( &t, NULL );
    kill( child, SIGKILL );

    int status;

    waitpid( child, &status, 0 );
    CHECK( WIFSIGNALED( status ) );

    int rows = rows_true( "kill" );

    most = rows > most ? rows : most;

    if( round % 10 )
      continue;

    A5Keep *k = a5keep_open( room( "kill" ), 10 );
    A5KeepRun *r = k ? a5keep_run( k, &NAME, 1 ) : NULL;

    CHECK( r != NULL );

    if( r )
      {
      A5KeepCount c = a5keep_count( r );

      CHECK( (int)( c.whole + c.part ) == rows );

      for( int b = 0; b < BLOCKS; b++ )
        {
        int32_t got[FRAMES];
        int lev;

        CHECK( a5keep_get( r, (uint32_t)b, 1, got, &lev, NULL ) == 0 );
        CHECK( holds( r, b, lev ) );
        }
      }

    a5keep_close( k );
    }

  CHECK( most > BLOCKS / 2 );
  }

/* change one byte of a file */
static void flip( const char *path, long at )
  {
  FILE *f = fopen( path, "r+b" );

  CHECK( f != NULL );
  fseek( f, at, SEEK_SET );

  int c = fgetc( f );

  fseek( f, at, SEEK_SET );
  fputc( c ^ 0x40, f );
  fclose( f );
  }

/* 5. the cut between the two flushes, and damage */
static void test_cut( void )
  {
  A5Keep *k = a5keep_open( room( "cut" ), 100 );
  A5KeepRun *r = a5keep_run( k, &NAME, 1 );

  for( int b = 0; b < 4; b++ )
    CHECK( put( r, b, 12 ) == 0 );

  a5keep_close( k );

  /* better samples reached the disk, their row did not */
  FILE *f = fopen( run_file( "cut", "s32" ), "r+b" );
  unsigned char bytes[A5K_BYTES];

  for( int i = 0; i < FRAMES; i++ )
    asp_st32( bytes + 4 * i, (uint32_t)master[0][i] );

  CHECK( f && fwrite( bytes, sizeof bytes, 1, f ) == 1 );
  fclose( f );

  flip( run_file( "cut", "map" ), A5K_HEAD + 1 * A5K_ROW + 4 ); /* the row of block 1 */
  flip( run_file( "cut", "s32" ), 2L * A5K_BYTES + 3 ); /* a high byte of block 2 */
  flip( run_file( "cut", "map" ), 44 ); /* the head */

  k = a5keep_open( room( "cut" ), 100 );
  r = a5keep_run( k, &NAME, 0 );
  CHECK( r != NULL );
  CHECK( holds( r, 0, 12 ) && holds( r, 1, A5K_NONE ) && holds( r, 2, A5K_NONE ) && holds( r, 3, 12 ) );

  /* damage that comes while the store is open is found when the block is read */
  flip( run_file( "cut", "s32" ), 3L * A5K_BYTES + 3 );
  CHECK( holds( r, 3, A5K_NONE ) );
  CHECK( put( r, 3, 12 ) == 0 );
  CHECK( holds( r, 3, 12 ) );
  a5keep_close( k );
  }

/* 6. a full queue says so at once, and the store is for one program at a time */
static void test_full( void )
  {
  A5Keep *k = a5keep_open( room( "full" ), 4 );
  A5KeepRun *r = a5keep_run( k, &NAME, 1 );
  int refused = 0;

  CHECK( a5keep_put( r, 0, 5, 0, master[0] ) == -1 );
  CHECK( a5keep_fault( k ).dropped == 5 );

  for( int i = 0; i < 100000 && ! refused; i++ )
    refused = a5keep_put( r, 0, 4, 0, master[0] ) == -1;

  CHECK( refused );

  errno = 0;
  CHECK( a5keep_open( room( "full" ), 4 ) == NULL && errno == EBUSY );

  pid_t child = fork();

  if( child == 0 )
    _exit( a5keep_open( room( "full" ), 4 ) == NULL && errno == EBUSY ? 0 : 1 );

  int status;

  waitpid( child, &status, 0 );
  CHECK( WIFEXITED( status ) && WEXITSTATUS( status ) == 0 );
  a5keep_close( k );
  }

/* run the parts in a directory that is removed afterwards */
int main( void )
  {
  char cmd[256];

  if( ! mkdtemp( tmp ) )
    return 1;

  make_master();
  test_order();
  test_low();
  test_silence();
  test_kill();
  test_cut();
  test_full();

  snprintf( cmd, sizeof cmd, "rm -rf %s", tmp );

  if( bad )
    printf( "kept for a look: %s\n", tmp );
  else if( system( cmd ) )
    printf( "could not remove %s\n", tmp );

  printf( bad ? "test_keep: %d FAILED\n" : "test_keep: ok\n", bad );

  return bad != 0;
  }
