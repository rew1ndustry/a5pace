/* a5show: levels and clips of sounds that are known */
#include <stdio.h>
#include <string.h>
#include "a5show.h"

static int bad;
#define CHECK( what )                                                                                                  \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( what ) )                                                                                                   \
      {                                                                                                                \
      printf( "NOT SO, line %d: %s\n", __LINE__, #what );                                                              \
      bad = 1;                                                                                                         \
      }                                                                                                                \
    } while( 0 )

#define FRAMES 9600
static int32_t pcm[2 * FRAMES];

// a tick of silence with n samples of v on one side, from a frame on
static void put( A5Level *l, int frame, int side, int n, int32_t v )
  {
  memset( pcm, 0, sizeof pcm );
  for( int i = 0; i < n; i++ )
    pcm[2 * ( frame + i ) + side] = v;
  a5level_add( l, pcm, FRAMES );
  }

int main( void )
  {
  A5Level l;
  char t[60];
  memset( &l, 0, sizeof l );

  // levels
  CHECK( a5level_db( &l ) == A5SHOW_SILENT );
  put( &l, 5, 0, 1, INT32_MAX );
  CHECK( a5level_db( &l ) == 0 );
  for( int i = 0; i < A5SHOW_LOOK; i++ )
    put( &l, 5, 1, 9, -( 1 << 30 ) );
  CHECK( a5level_db( &l ) == -6 || a5level_db( &l ) == -7 );
  for( int i = 0; i < A5SHOW_LOOK; i++ )
    put( &l, 5, 1, 9, 1 );
  CHECK( a5level_db( &l ) <= -186 && a5level_db( &l ) >= -192 );
  CHECK( ! l.clips );

  // one or two samples at the top are no clip; three are, of a 16 or a 24 bit card, and below zero too
  put( &l, 5, 0, 2, INT32_MAX );
  CHECK( ! l.clips );
  put( &l, 5, 0, 3, 0x7fff0000 );
  CHECK( l.clips == 1 );
  put( &l, 5, 1, 3, INT32_MIN );
  CHECK( l.clips == 2 );
  put( &l, 5, 1, 900, 0x7ffffff0 );
  CHECK( l.clips == 3 );
  put( &l, 5, 1, 900, 0x7ffe0000 );
  CHECK( l.clips == 3 );

  // a clip that goes over from one tick to the next
  put( &l, FRAMES - 2, 0, 2, INT32_MAX );
  CHECK( l.clips == 3 );
  put( &l, 0, 0, 1, INT32_MAX );
  CHECK( l.clips == 4 );

  // the words
  a5level_words( &l, t, sizeof t );
  CHECK( strstr( t, "CLIP" ) );
  for( int i = 0; i < 20; i++ )
    put( &l, 0, 0, 0, 0 );
  a5level_words( &l, t, sizeof t );
  CHECK( ! strcmp( t, "silent (clips 4)" ) );

  if( ! bad )
    printf( "all show tests passed\n" );
  return bad;
  }
