/* what the sender puts in the next packet, see a5say.h */
#include <stdlib.h>
#include <string.h>
#include "a5say.h"

#define KEPT 64 /* ticks kept for sending again */
#define ROOM ( KEPT * A5SAY_TICK ) /* blocks */
#define SAMPLES ( A5K_BLOCK * A5K_CH )
#define TICK_MS 200
#define LEAST_MS 20 /* never plan for less time than this */
#define PEAK_OF 8 /* blocks whose peak sets the mask of a packet */

enum
  {
  SENT, /* or left out, or nobody was there */
  FRESH,
  AGAIN
  };

struct A5Say
  {
  int32_t pcm[ROOM * SAMPLES];
  unsigned char state[ROOM];
  int64_t blocks, fresh; /* blocks so far, and the first that has not had its turn */
  int asked; /* how many are to be sent again */
  int64_t until; /* when the next tick comes */
  int depth;
  int64_t left_out;
  };

// make one
A5Say *a5say_new( void )
  {
  A5Say *s = calloc( 1, sizeof *s );
  if( s )
    s->depth = A5SAY_LEAST;
  return s;
  }

// free it
void a5say_free( A5Say *s )
  {
  free( s );
  }

// change what is to be done with a block
static void mark( A5Say *s, int64_t block, int state )
  {
  unsigned char *was = s->state + block % ROOM;
  s->asked += ( state == AGAIN ) - ( *was == AGAIN );
  *was = (unsigned char)state;
  }

// a tick
void a5say_tick( A5Say *s, const int32_t *pcm, int64_t now )
  {
  // what has waited a whole round is lost to live sound
  if( s->blocks - s->fresh > ROOM - A5SAY_TICK )
    {
    s->fresh += A5SAY_TICK;
    s->left_out += A5SAY_TICK;
    }
  for( int i = 0; i < A5SAY_TICK; i++ )
    mark( s, s->blocks + i, FRESH );
  memcpy( s->pcm + s->blocks % ROOM * SAMPLES, pcm, A5SAY_TICK * A5K_BYTES );
  s->blocks += A5SAY_TICK;
  s->until = now + TICK_MS;
  }

// send these again
void a5say_again( A5Say *s, uint32_t first, int n )
  {
  for( int64_t b = first; b < (int64_t)first + n; b++ )
    if( b < s->fresh && b >= s->blocks - ROOM )
      mark( s, b, AGAIN );
  }

// nobody is listening
void a5say_empty( A5Say *s )
  {
  for( int i = 0; i < ROOM; i++ )
    s->state[i] = SENT;
  s->asked = 0;
  s->fresh = s->blocks;
  }

// can it still be there in time
static int in_time( int64_t block, const A5SayLine *l )
  {
  return l->next == A5SAY_ANY || ( block / A5SAY_TICK - l->next ) * TICK_MS > l->margin;
  }

// the first block to send now, or -1
static int64_t choose( A5Say *s, const A5SayLine *l )
  {
  for( int64_t b = s->blocks > ROOM ? s->blocks - ROOM : 0; s->asked && b < s->fresh; b++ )
    if( s->state[b % ROOM] == AGAIN )
      {
      if( in_time( b, l ) )
        return b;
      mark( s, b, SENT );
      }

  for( ; s->fresh < s->blocks; s->fresh++ )
    {
    if( in_time( s->fresh, l ) )
      return s->fresh;
    mark( s, s->fresh, SENT );
    s->left_out++;
    }
  return -1;
  }

// code from a block on at a depth. 0 if the codec failed
static int code( const int32_t *pcm, int n, int depth, const A5SayLine *l, A5SayPacket *p )
  {
  p->shift = a5pack_shift( pcm, n < PEAK_OF ? n : PEAK_OF, depth, l->floor );
  p->len = a5pack_sound( pcm, n, p->shift, p->data, &p->n );
  return p->len > 0;
  }

// the next packet
int a5say_next( A5Say *s, int64_t now, const A5SayLine *l, A5SayPacket *p )
  {
  int64_t block = choose( s, l );
  if( block < 0 )
    return 0;

  // as many as follow each other and have the same state, and lie side by side in the ring
  int n = 1, state = s->state[block % ROOM];
  while( n < A5K_MOST && block + n < s->blocks && ( block + n ) % ROOM && s->state[( block + n ) % ROOM] == state )
    n++;
  const int32_t *pcm = s->pcm + block % ROOM * SAMPLES;

  // all that waits should be gone when the next tick comes: that gives the bytes for a block
  int64_t time = s->until - now > LEAST_MS ? s->until - now : LEAST_MS;
  int64_t room = l->rate * time / 1000, waiting = a5say_waiting( s );

  // from the last depth, up while there is room, or down until there is
  int depth = s->depth > l->most ? l->most : s->depth;
  A5SayPacket try;
  if( ! code( pcm, n, depth, l, p ) )
    return 0;
  if( (int64_t)( p->len + (size_t)l->over ) * waiting <= room * p->n )
    while( depth < l->most && p->shift > 32 - l->floor && code( pcm, n, depth + 1, l, &try ) &&
           (int64_t)( try.len + (size_t)l->over ) * waiting <= room * try.n )
      {
      depth++;
      *p = try;
      }
  else
    while( depth > A5SAY_LEAST && (int64_t)( p->len + (size_t)l->over ) * waiting > room * p->n )
      if( ! code( pcm, n, --depth, l, p ) )
        return 0;

  s->depth = depth;
  p->first = (uint32_t)block;
  p->again = state == AGAIN;
  for( int i = 0; i < p->n; i++ )
    mark( s, block + i, SENT );
  if( ! p->again )
    s->fresh = block + p->n;
  return 1;
  }

// how it stands
uint32_t a5say_blocks( const A5Say *s )
  {
  return (uint32_t)s->blocks;
  }

int a5say_waiting( const A5Say *s )
  {
  return (int)( s->blocks - s->fresh ) + s->asked;
  }

int64_t a5say_left_out( const A5Say *s )
  {
  return s->left_out;
  }

int a5say_depth( const A5Say *s )
  {
  return s->depth;
  }
