/* level, clipping and the line on the terminal, see a5show.h */
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "a5show.h"

static int on, wide; /* wide: how much of the line is on the screen now. stderr's lock guards it */

// a tick
void a5level_add( A5Level *l, const int32_t *pcm, int frames )
  {
  uint32_t peak = 0;
  int clip = 0;
  for( int i = 0; i < 2 * frames; i++ )
    {
    uint32_t v = pcm[i] < 0 ? 0u - (uint32_t)pcm[i] : (uint32_t)pcm[i];
    if( v > peak )
      peak = v;
    if( v < A5SHOW_FULL )
      l->run[i & 1] = 0;
    else if( l->run[i & 1] < A5SHOW_RUN )
      l->run[i & 1]++;
    clip |= l->run[i & 1] == A5SHOW_RUN;
    }

  l->peak[l->at] = peak;
  l->at = ( l->at + 1 ) % A5SHOW_LOOK;
  l->ticks++;
  if( clip )
    {
    l->clips++;
    l->last = l->ticks;
    }
  }

// dB, counted down a step at a time: this is only a reading
int a5level_db( const A5Level *l )
  {
  uint32_t peak = 0;
  for( int i = 0; i < A5SHOW_LOOK; i++ )
    if( l->peak[i] > peak )
      peak = l->peak[i];
  if( ! peak )
    return A5SHOW_SILENT;

  int db = 0;
  for( double top = 2147483648.0 * 0.8912509; top > peak; top *= 0.8912509 )
    db--;
  return db;
  }

// lately
int a5level_clips( const A5Level *l, int ticks )
  {
  return l->clips && l->ticks - l->last < ticks;
  }

// in words
void a5level_words( const A5Level *l, char *t, int n )
  {
  int db = a5level_db( l );
  char loud[20] = "silent";
  if( db != A5SHOW_SILENT )
    snprintf( loud, sizeof loud, "%3d dB", db );

  if( a5level_clips( l, 15 ) )
    snprintf( t, (size_t)n, "%s CLIP", loud );
  else if( l->clips )
    snprintf( t, (size_t)n, "%s (clips %lld)", loud, (long long)l->clips );
  else
    snprintf( t, (size_t)n, "%s", loud );
  }

// from now on
void a5show_on( void )
  {
  on = 1;
  }

int a5show_is_on( void )
  {
  return on;
  }

// the line, and blanks over what is left of the last one
void a5show_line( const char *t )
  {
  if( ! on )
    return;
  struct winsize w;
  int room = ioctl( 2, TIOCGWINSZ, &w ) == 0 && w.ws_col > 1 ? w.ws_col - 1 : 79, n = (int)strlen( t );
  n = n < room ? n : room;

  flockfile( stderr );
  int over = wide < room ? wide : room;
  fprintf( stderr, "\r%.*s%*s", n, t, over > n ? over - n : 0, "" );
  fflush( stderr );
  wide = n;
  funlockfile( stderr );
  }

// a line of its own
void a5show_say( const char *t )
  {
  flockfile( stderr );
  if( wide )
    fprintf( stderr, "\r%*s\r", wide, "" );
  wide = 0;
  fprintf( stderr, "%s\n", t );
  funlockfile( stderr );
  }
