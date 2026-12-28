/* the throttle, see a5rate.h */
#include <string.h>
#include "a5rate.h"
#include "a5chunk.h"

#define LEAST 8000 /* bytes a second: 64 kbit/s */
#define LOOK 200 /* ms between looks */
#define HELD_BAD 100 /* ms held up that mean the line is full */
#define HELD_AWFUL 300
#define LOST_BAD 100 /* per thousand */
#define LOST_AWFUL 300
#define CALM 1000 /* ms to let a cut do its work */
#define STRETCH 15000 /* ms the shortest way is remembered, at least */

// a limit in kbit/s as bytes a second
static int64_t limit( int kbit )
  {
  return ( kbit > 0 ? kbit : 50000 ) * (int64_t)125;
  }

// keep the speed in its bounds
static void bound( A5Rate *r )
  {
  if( r->rate > r->most )
    r->rate = r->most;
  if( r->rate < LEAST )
    r->rate = LEAST;
  }

// start
void a5rate_start( A5Rate *r, int64_t now, int kbit, int most_kbit )
  {
  memset( r, 0, sizeof *r );
  r->rate = kbit * (int64_t)125;
  r->most = limit( most_kbit );
  r->depth = A5CHUNK_MIN;
  bound( r );
  a5rate_again( r, now );
  }

// a new limit
void a5rate_most( A5Rate *r, int most_kbit )
  {
  r->most = limit( most_kbit );
  bound( r );
  }

// measure afresh
void a5rate_again( A5Rate *r, int64_t now )
  {
  r->started = 0;
  r->held = r->lost = r->tried = 0;
  r->calm = now + CALM;
  }

// look at what arrived, and choose the speed
void a5rate_report( A5Rate *r, int64_t now, uint32_t high, uint32_t count, uint32_t bytes, int32_t way )
  {
  if( ! r->started )
    {
    r->started = 1;
    r->at = r->stretch = now;
    r->high = high;
    r->count = count;
    r->bytes = bytes;
    r->least = r->least_now = way;
    return;
    }

  if( way < r->least_now )
    r->least_now = way;
  if( now - r->stretch > STRETCH )
    {
    r->least = r->least_now;
    r->least_now = way;
    r->stretch = now;
    }
  int32_t least = r->least < r->least_now ? r->least : r->least_now;

  int64_t took = now - r->at;
  if( took < LOOK )
    return;

  int64_t sent = (int32_t)( high - r->high ), got = (int32_t)( count - r->count );
  int64_t speed = (int64_t)( bytes - r->bytes ) * 1000 / took;
  r->held = way - least;
  if( sent >= 10 )
    r->lost = got >= sent ? 0 : (int)( ( sent - got ) * 1000 / sent );
  else
    r->lost = 0;
  r->arrived = r->arrived ? ( r->arrived * 3 + speed ) / 4 : speed;
  r->at = now;
  r->high = high;
  r->count = count;
  r->bytes = bytes;

  if( now < r->calm )
    return;

  // less was sent, and as much is lost as before: that is a poor radio and not a full line. asking again makes up for it
  if( r->tried && r->held <= HELD_BAD && r->lost * 4 >= r->tried * 3 )
    r->usual = r->lost < 400 ? r->lost : 400;
  r->tried = 0;
  if( r->lost < r->usual )
    r->usual -= ( r->usual - r->lost + 15 ) / 16;

  // full: a little under what gets through. the queue on the way then empties
  if( r->held > HELD_BAD || r->lost > LOST_BAD + r->usual )
    {
    int64_t to = speed * 27 / 32, half = r->rate / 2;
    int awful = r->held > HELD_AWFUL || r->lost > LOST_AWFUL + r->usual;
    if( to < half && ! awful )
      to = half;
    if( r->held <= HELD_BAD )
      r->tried = r->lost;
    if( to < r->rate )
      {
      r->before = r->rate;
      r->rate = to;
      r->cuts++;
      }
    r->calm = now + CALM;
    bound( r );
    return;
    }

  // well, and most of it in use: try a little more. well under the speed before the cut, more quickly: a cut can be a
  // false alarm
  if( r->arrived * 2 > r->rate )
    r->rate += r->rate < r->before * 3 / 4 ? r->rate / 8 : r->rate / 32;
  bound( r );
  }

// as many bits as fit
int a5rate_depth( A5Rate *r, size_t waiting, int left, A5RateSize size, void *user )
  {
  // a tick's share of the speed, less what must be sent again (1/8, or more on a poor line), and less a fifth of what still waits:
  // the buffer gives time to catch up. but never more than can be there in time
  int64_t share = r->rate * ASP_TICK / 48000, again = r->usual * 3 / 2;
  int64_t most = r->rate * ( left > 0 ? left : 0 ) / 1000 - (int64_t)waiting;
  int64_t room = share - share * ( again > 125 ? again : 125 ) / 1000 - (int64_t)waiting / 5;
  if( room > most )
    room = most;
  int d = r->depth ? r->depth : A5CHUNK_MIN;

  if( (int64_t)size( user, d ) <= room )
    {
    if( d < A5CHUNK_MAX && (int64_t)size( user, d + 1 ) <= room )
      d++;
    return r->depth = d;
    }

  // halve the distance until the most that fits is found
  int fits = 0, over = d;
  int low = A5CHUNK_MIN;
  while( low < over )
    {
    int mid = ( low + over ) / 2;
    if( (int64_t)size( user, mid ) <= room )
      {
      fits = mid;
      low = mid + 1;
      }
    else
      over = mid;
    }

  if( fits )
    return r->depth = fits;

  // the fewest bits, if they can be there in time. an empty queue always gets them, or a very slow line would never hear anything
  r->depth = A5CHUNK_MIN;
  return waiting && (int64_t)size( user, A5CHUNK_MIN ) > most ? 0 : A5CHUNK_MIN;
  }
