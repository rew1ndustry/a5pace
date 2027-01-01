/* a5tream both: two machines send to each other and hear each other at once, and each keeps everything in a store
   (docs/A5TREAM-DUPLEX.md).

     a5tream both --store DIR [options] < sound > sound

   the parts that decide are elsewhere, without sockets: a5say chooses what goes into a packet, a5ear is the
   listener's buffer, a5rate is the throttle, a5fill asks for what is missing in the store and answers the same. a5net
   seals, and finds the other. this file is the threads, the clock, and which comes first: live sound, then filling in.

   the packets, besides those described in a5fill.h. numbers are little endian:

     hello  role, to (8): "I am here". to is 0 until the other is known. role 'b' asks, and is answered with 'B'
     report to (8), ts, next tick to be heard, highest packet number, packets, bytes, way there (4 each), has it a way
            (1), n (1), and for each span of blocks missing in live sound: first (4), blocks (1)
     sound  the head, and blocks coded by a5pack_sound

   the head of sound, fill and low: type, level, blocks, again (1 each), first block (4), packet number, ts, ts of the
   last report, its age (4 each). the run that live sound belongs to is the id of the program that sent it */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "a5ear.h"
#include "a5fill.h"
#include "a5net.h"
#include "a5pack.h"
#include "a5rate.h"
#include "a5say.h"
#include "plat.h"

#define SAMPLES ( ASP_TICK * 2 )
#define SOURCE 16 /* ticks between the reader and the network */
#define REPORT_MS 50
#define HUSH_MS 300 /* no report for so long: the line is cut */
#define AWAY_MS 3000 /* nothing for so long: look for the other again */
#define WANTS 120 /* spans in a report */
#define OVER ( HEAD + A5F_HEAD + A5SEAL_TAG + 28 ) /* bytes of a packet besides its sound, the network's own too */
#define QUIET_TICKS 15 /* the input is idle after so many quiet ticks: 3 s */
#define LINGER_MS 2000 /* all is filled in on both sides: stay a little, so that the other knows it too */

typedef struct
  {
  Net net;
  Options *o;
  A5Fill *fill;
  A5Say *say;
  int stop;

  /* the input. `in` guards it */
  pthread_mutex_t in;
  pthread_cond_t room;
  int wake[2], from, n, done;
  int32_t *source;
  int quiet, ended, lost;

  /* the other side, and what was measured of the line both ways. `lock` guards these and the ear */
  pthread_mutex_t lock;
  A5Ear *ear;
  int with, met, begun; /* met: there was one before. begun: its sound has */
  unsigned char id[8];
  struct sockaddr_in at;
  int64_t heard, told_us, reported; /* the last packet, the last report, and when we last reported */
  uint32_t high, count, bytes, ts;
  int32_t way;
  int have_way, rtt, bits;
  A5Rate rate;
  int64_t paced, purse; /* bytes that may go now, times 1000 */
  uint32_t pn, their_ts;
  int next;
  int64_t live_bytes, fill_bytes, again, all_since, progress;
  A5Level mine, theirs; /* what goes in, and what is heard */
  } Both;

/* ------------------------------------------------------------------ the input */

// whole ticks from stdin. a file is read at the speed of the clock, anything else at its own. the last is filled up
// with silence
static void *reader( void *user )
  {
  Both *b = user;
  struct stat st;
  struct timespec from;
  int file = fstat( 0, &st ) == 0 && S_ISREG( st.st_mode ), end = 0;
  unsigned char *bytes = malloc( TICK_BYTES );
  clock_gettime( CLOCK_MONOTONIC, &from );

  for( int64_t k = 0; bytes && ! end && ! stopped; k++ )
    {
    size_t got = 0;
    while( got < TICK_BYTES && ! stopped )
      {
      ssize_t n = read( 0, bytes + got, TICK_BYTES - got );
      if( n < 0 && errno == EINTR )
        continue;
      if( n <= 0 )
        {
        end = 1;
        break;
        }
      got += (size_t)n;
      }
    if( ! got )
      break;
    memset( bytes + got, 0, TICK_BYTES - got );
    if( file )
      until( &from, ( k + 1 ) * TICK_MS * 1000000 );

    pthread_mutex_lock( &b->in );
    while( b->n == SOURCE && ! b->stop )
      pthread_cond_wait( &b->room, &b->in );
    if( b->n < SOURCE )
      {
      int32_t *to = b->source + (size_t)( ( b->from + b->n ) % SOURCE ) * SAMPLES;
      for( int i = 0; i < SAMPLES; i++ )
        to[i] = (int32_t)asp_ld32( bytes + 4 * ( b->o->from == 1 ? i & ~1 : b->o->from == 2 ? i | 1 : i ) );
      b->n++;
      }
    pthread_mutex_unlock( &b->in );
    if( write( b->wake[1], "", 1 ) < 0 )
      break;
    }

  free( bytes );
  pthread_mutex_lock( &b->in );
  b->done = 1;
  pthread_mutex_unlock( &b->in );
  return NULL;
  }

// is this tick quiet: none of it uses more than so many bits
static int is_quiet( const int32_t *pcm, int bits )
  {
  uint32_t any = 0;
  for( int i = 0; i < SAMPLES; i++ )
    any |= (uint32_t)( pcm[i] < 0 ? ~pcm[i] : pcm[i] );
  return bits >= 32 || any >> ( bits > 0 ? bits - 1 : 0 ) == 0;
  }

// what the reader has: into the store whole, and to live sound
static void take_input( Both *b, int64_t now )
  {
  static int32_t pcm[SAMPLES];
  for( ;; )
    {
    pthread_mutex_lock( &b->in );
    int have = b->n > 0, done = b->done;
    if( have )
      {
      memcpy( pcm, b->source + (size_t)b->from * SAMPLES, TICK_BYTES );
      b->from = ( b->from + 1 ) % SOURCE;
      b->n--;
      pthread_cond_signal( &b->room );
      }
    pthread_mutex_unlock( &b->in );

    if( ! have )
      {
      if( done && ! b->ended )
        {
        b->ended = 1;
        a5fill_ended( b->fill );
        say( "the input has ended, after %u ticks", a5say_blocks( b->say ) / A5SAY_TICK );
        }
      return;
      }
    if( a5fill_mine( b->fill, a5say_blocks( b->say ), A5SAY_TICK, pcm ) && ! b->lost++ )
      say( "the store does not keep up, or is full: some of my own sound is lost to it" );
    a5say_tick( b->say, pcm, now );
    a5level_add( &b->mine, pcm, ASP_TICK );
    say_clip( b->o, &b->mine, now );
    b->quiet = is_quiet( pcm, b->o->idle ) ? b->quiet + 1 : 0;
    if( ! b->with )
      a5say_empty( b->say );
    }
  }

/* ------------------------------------------------------------------ from the network */

// found the other: it knows our id, so this is no old copy
static void meet( Both *b, const unsigned char *id, const struct sockaddr_in *from, int64_t now )
  {
  int same = b->met && ! memcmp( b->id, id, 8 );
  say( "%s %02x%02x at %s:%d", same ? "back with" : "with", id[0], id[1], inet_ntoa( from->sin_addr ),
       ntohs( from->sin_port ) );
  b->with = b->met = 1;
  b->at = *from;
  b->heard = b->told_us = b->paced = now;
  b->reported = b->purse = 0;
  b->next = A5SAY_ANY;
  if( same )
    {
    a5rate_again( &b->rate, now );
    return;
    }
  memcpy( b->id, id, 8 );
  b->begun = b->have_way = 0;
  b->high = b->count = b->bytes = b->ts = b->their_ts = b->pn = 0;
  a5rate_start( &b->rate, now, b->o->start, b->o->max );
  a5fill_with( b->fill, id );
  }

// a report: feed the throttle, and send again what is missing
static void on_report( Both *b, const unsigned char *p, int n, const struct sockaddr_in *from, int64_t now )
  {
  if( n < 35 || memcmp( p + 1, b->net.id, 8 ) )
    return;

  // a short cut in the line says nothing about its speed
  if( now - b->told_us > HUSH_MS )
    a5rate_again( &b->rate, now );
  b->at = *from;
  b->told_us = now;
  b->their_ts = asp_ld32( p + 9 );
  b->next = (int32_t)asp_ld32( p + 13 );
  if( p[33] )
    a5rate_report( &b->rate, now, asp_ld32( p + 17 ), asp_ld32( p + 21 ), asp_ld32( p + 25 ),
                   (int32_t)asp_ld32( p + 29 ) );
  for( int i = 0; i < p[34] && 40 + 5 * i <= n; i++ )
    a5say_again( b->say, asp_ld32( p + 35 + 5 * i ), p[39 + 5 * i] );
  }

// the head of sound of any kind: count it, and see how long it took
static void on_head( Both *b, const unsigned char *p, int n, int64_t now )
  {
  uint32_t pn = asp_ld32( p + 8 ), ts = asp_ld32( p + 12 ), echo = asp_ld32( p + 16 );
  if( (int32_t)( pn - b->high ) > 0 )
    b->high = pn;
  b->count++;
  b->bytes += (uint32_t)( HEAD + n + A5SEAL_TAG );
  int32_t way = (int32_t)( (uint32_t)now - ts );
  if( ! b->have_way || way < b->way )
    b->way = way;
  b->have_way = 1;
  if( echo )
    b->rtt = (int)( (uint32_t)now - echo - asp_ld32( p + 20 ) );
  }

// live sound: to the ear, and into the store
static void on_sound( Both *b, const unsigned char *p, int n )
  {
  static int32_t pcm[A5K_MOST * A5K_BLOCK * A5K_CH];
  uint32_t first = asp_ld32( p + 4 );
  int level = p[1], k = p[2];
  if( level > 31 || a5pack_sound_open( p + A5F_HEAD, (size_t)( n - A5F_HEAD ), k, pcm ) )
    return;
  if( ! b->begun )
    {
    b->begun = 1;
    a5ear_start( b->ear, first, b->o->buffer / TICK_MS, b->o->most / TICK_MS );
    }
  a5ear_put( b->ear, first, k, level, p[3], pcm );
  a5fill_heard( b->fill, b->id, first, k, level, pcm );
  b->bits = 32 - level;
  }

// all that has come
static void take_all( Both *b, int64_t now )
  {
  unsigned char p[2048];
  struct sockaddr_in from;
  int n;
  while( ( n = net_take( &b->net, p, sizeof p, &from ) ) >= 0 )
    {
    const unsigned char *d = p + HEAD;
    int mine = b->with && ! memcmp( p + 4, b->id, 8 );
    if( n >= 10 && d[0] == HELLO && ( d[1] == 'b' || d[1] == 'B' ) )
      {
      // whoever asks is answered, also when we think we are together: the other may have lost us in a cut that we did
      // not notice
      if( d[1] == 'b' && ( ! b->with || mine ) )
        net_hello( &b->net, &from, 'B', p + 4 );
      if( ! b->with && ! memcmp( d + 2, b->net.id, 8 ) )
        {
        meet( b, p + 4, &from, now );
        mine = 1;
        }
      }

    // it reports to us, so it knows us: as good as a hello, and there are 20 a second
    if( ! b->with && n >= 35 && d[0] == REPORT && ! memcmp( d + 1, b->net.id, 8 ) )
      {
      meet( b, p + 4, &from, now );
      mine = 1;
      }
    if( ! n || ! mine )
      continue;

    b->heard = now;
    if( d[0] == REPORT )
      on_report( b, d, n, &from, now );
    else if( d[0] == SOUND || d[0] == FILL || d[0] == LOW )
      {
      if( n <= A5F_HEAD )
        continue;
      on_head( b, d, n, now );
      if( d[0] == SOUND )
        on_sound( b, d, n );
      else
        a5fill_take( b->fill, d, (size_t)n, now );
      }
    else if( d[0] == RUNS || d[0] == WANT || d[0] == DONE )
      a5fill_take( b->fill, d, (size_t)n, now );
    }
  }

/* ------------------------------------------------------------------ to the network */

// how it is here, and what is missing
static void report( Both *b, int64_t now )
  {
  unsigned char packet[PACKET], *p = packet + HEAD;
  A5EarSpan w[WANTS];
  int again = b->rtt * 3 / 2 + 60;
  again = again < 120 ? 120 : again > 1000 ? 1000 : again;
  int n = b->begun ? a5ear_wants( b->ear, now, 20, again, w, WANTS ) : 0;

  p[0] = REPORT;
  memcpy( p + 1, b->id, 8 );
  asp_st32( p + 9, (uint32_t)now );
  asp_st32( p + 13, (uint32_t)( b->begun ? a5ear_next( b->ear ) : A5SAY_ANY ) );
  asp_st32( p + 17, b->high );
  asp_st32( p + 21, b->count );
  asp_st32( p + 25, b->bytes );
  asp_st32( p + 29, (uint32_t)b->way );
  p[33] = (unsigned char)b->have_way;
  p[34] = (unsigned char)n;
  for( int i = 0; i < n; i++ )
    {
    asp_st32( p + 35 + 5 * i, w[i].first );
    p[39 + 5 * i] = (unsigned char)w[i].n;
    }
  net_put( &b->net, &b->at, packet, (size_t)( 35 + 5 * n ) );
  b->have_way = 0;
  b->reported = now;
  }

// fill in what belongs to the network in a head, and send. returns the bytes on the line
static size_t send_sound( Both *b, unsigned char *packet, size_t n, int64_t now )
  {
  unsigned char *p = packet + HEAD;
  asp_st32( p + 8, ++b->pn );
  asp_st32( p + 12, (uint32_t)now );
  asp_st32( p + 16, b->their_ts );
  asp_st32( p + 20, (uint32_t)( now - b->told_us ) );
  net_put( &b->net, &b->at, packet, n );
  return HEAD + n + A5SEAL_TAG;
  }

// send what the throttle lets go now: live sound first, and then what fills in
static void pace( Both *b, int64_t now )
  {
  int64_t most = b->rate.rate * 20;
  if( most < 3 * PACKET * 1000 )
    most = 3 * PACKET * 1000;
  b->purse += b->rate.rate * ( now - b->paced );
  b->paced = now;
  if( b->purse > most )
    b->purse = most;

  // the line is cut: what goes now is lost, so keep it
  if( now - b->told_us > HUSH_MS )
    return;

  // an eighth is kept for what must be sent again, or more on a poor line
  int spare = b->rate.usual * 3 / 2;
  A5SayLine l = { b->rate.rate * ( 1000 - ( spare > 125 ? spare : 125 ) ) / 1000,
                  b->next,
                  b->rtt / 2 + b->rate.held + 40,
                  b->quiet >= QUIET_TICKS ? A5SAY_LEAST : 32,
                  b->o->depth,
                  OVER };
  while( b->purse > 0 )
    {
    unsigned char packet[PACKET], *p = packet + HEAD;
    A5SayPacket s;
    size_t n;
    if( a5say_next( b->say, now, &l, &s ) )
      {
      p[0] = SOUND;
      p[1] = (unsigned char)s.shift;
      p[2] = (unsigned char)s.n;
      p[3] = (unsigned char)s.again;
      asp_st32( p + 4, s.first );
      memcpy( p + A5F_HEAD, s.data, s.len );
      n = send_sound( b, packet, A5F_HEAD + s.len, now );
      b->live_bytes += (int64_t)n;
      b->again += s.again;
      }
    else if( ( n = a5fill_next( b->fill, p ) ) )
      {
      n = send_sound( b, packet, n, now );
      b->fill_bytes += (int64_t)n;
      }
    else
      break;
    b->purse -= (int64_t)n * 1000;
    }
  }

// hellos while we are alone; reports and messages when we are not
static void care( Both *b, int64_t now )
  {
  net_care( &b->net, now );
  if( b->with && now - b->heard > AWAY_MS )
    {
    say( "nothing from the other for 3 s: looking for it" );
    b->with = 0;
    a5say_empty( b->say );
    }
  if( b->net.meet )
    a5meet_every( b->net.meet, b->with ? 5000 : 3000 );

  if( b->with )
    {
    if( now - b->reported >= REPORT_MS )
      report( b, now );
    a5fill_past( b->fill, b->begun ? (int64_t)a5ear_next( b->ear ) * A5EAR_TICK : -1 );
    uint32_t blocks;
    if( b->begun && a5fill_other_ended( b->fill, &blocks ) )
      a5ear_end( b->ear, blocks );
    unsigned char packet[PACKET];
    size_t n;
    while( ( n = a5fill_speak( b->fill, now, b->rtt, packet + HEAD ) ) )
      net_put( &b->net, &b->at, packet, n );
    return;
    }

  if( now < b->net.hello_at )
    return;
  b->net.hello_at = now + 250;
  if( b->net.peer.sin_port )
    net_hello( &b->net, &b->net.peer, 'b', NULL );
  if( b->met )
    net_hello( &b->net, &b->at, 'b', b->id );
  for( int i = 0; i < b->net.others; i++ )
    for( int k = 0; k < b->net.other[i].n && b->net.other[i].role == 'b'; k++ )
      net_hello( &b->net, b->net.other[i].at + k, 'b', NULL );
  }

/* ------------------------------------------------------------------ figures and commands */

// what is heard
static void figures_in( Both *b, char *t, size_t n )
  {
  A5EarCount c = a5ear_count( b->ear );
  snprintf( t, n,
            "ticks=%lld played=%lld gaps=%lld holds=%lld waits=%lld missing=%lld skips=%lld shifts=%lld late=%lld "
            "ahead=%d buffer=%d bits=%d rtt=%d connected=%d peak=%d clips=%lld",
            (long long)c.out, (long long)c.played, (long long)c.gaps, (long long)c.holds, (long long)c.waits,
            (long long)c.missing, (long long)c.skips, (long long)c.shifts, (long long)c.late, a5ear_ahead( b->ear ),
            a5ear_buffer( b->ear ), b->bits, b->rtt, b->with, a5level_db( &b->theirs ), (long long)b->theirs.clips );
  }

// what is sent
static void figures_out( Both *b, char *t, size_t n )
  {
  snprintf(
      t, n,
      "sent=%u kbit=%d depth=%d idle=%d held=%d lost=%d cuts=%d waiting=%d left_out=%lld again=%lld live_bytes=%lld "
      "fill_bytes=%lld peak=%d clips=%lld",
      a5say_blocks( b->say ) / A5SAY_TICK, (int)( b->rate.rate / 125 ), a5say_depth( b->say ), b->quiet >= QUIET_TICKS,
      b->rate.held, b->rate.lost, b->rate.cuts, a5say_waiting( b->say ), (long long)a5say_left_out( b->say ),
      (long long)b->again, (long long)b->live_bytes, (long long)b->fill_bytes, a5level_db( &b->mine ),
      (long long)b->mine.clips );
  }

// what is kept
static void figures_kept( Both *b, char *t, size_t n )
  {
  A5FillCount c = a5fill_count( b->fill );
  snprintf(
      t, n,
      "theirs=%lld whole=%lld part=%lld none=%lld runs=%d full=%d other_full=%d batches=%lld dropped=%lld bad=%lld "
      "fault=%d",
      (long long)c.blocks, (long long)c.whole, (long long)c.part, (long long)c.none, c.known, c.full,
      a5fill_other_full( b->fill ), (long long)c.asked, (long long)c.fault.dropped, (long long)c.fault.bad,
      c.fault.fault );
  }

// all three, by what they are about
static void tell( Both *b, void ( *line )( Both *b, int client, const char *t ), int client )
  {
  char t[600], u[700];
  figures_in( b, t, sizeof t );
  snprintf( u, sizeof u, "in: %s", t );
  line( b, client, u );
  figures_out( b, t, sizeof t );
  snprintf( u, sizeof u, "out: %s", t );
  line( b, client, u );
  figures_kept( b, t, sizeof t );
  snprintf( u, sizeof u, "store: %s", t );
  line( b, client, u );
  }

static void line_ctl( Both *b, int client, const char *t )
  {
  ctl_say( b->net.ctl, client, "%s", t );
  }

static void line_say( Both *b, int client, const char *t )
  {
  (void)b;
  (void)client;
  say( "%s", t );
  }

// a command from the control port: STATUS, MAX n, DEPTH n, IDLE n, HELP, QUIT. the lock is held
static void command( void *user, int client, const char *line )
  {
  Both *b = user;
  int v;
  if( ! strcmp( line, "QUIT" ) )
    stopped = 1;
  else if( ! strcmp( line, "HELP" ) )
    {
    ctl_say( b->net.ctl, client, "STATUS    the figures: in, out and store" );
    ctl_say( b->net.ctl, client, "MAX n     never send faster than n kbit/s; 0: no limit" );
    ctl_say( b->net.ctl, client, "DEPTH n   never send more than the top n bits live, 8 to 32" );
    ctl_say( b->net.ctl, client, "IDLE n    input under n bits for 3 s counts as idle; 0: never" );
    ctl_say( b->net.ctl, client, "QUIT      stop, and close the store" );
    }
  else if( ! strcmp( line, "STATUS" ) )
    tell( b, line_ctl, client );
  else if( sscanf( line, "MAX %d", &v ) == 1 && v >= 0 && v <= 1000000 )
    {
    b->o->max = v;
    a5rate_most( &b->rate, v );
    }
  else if( sscanf( line, "DEPTH %d", &v ) == 1 && v >= A5SAY_LEAST && v <= 32 )
    b->o->depth = v;
  else if( sscanf( line, "IDLE %d", &v ) == 1 && v >= 0 && v <= 32 )
    b->o->idle = v;
  else
    {
    ctl_err( b->net.ctl, client, "STATUS, MAX kbit, DEPTH 8 to 32, IDLE 0 to 32, HELP or QUIT" );
    return;
    }
  ctl_ok( b->net.ctl, client );
  }

/* ------------------------------------------------------------------ what is left over */

#define PER_S ( 48000.0 / A5K_BLOCK ) /* blocks in a second */
#define TAIL ( 3 * 48000 / A5K_BLOCK ) /* so much at the end is always on its way when a link is stopped */

// while finishing: how far it is
static void progress( Both *b, int64_t now )
  {
  if( b->o->verbose || b->o->quiet || a5show_is_on() || now - b->progress < 5000 )
    return;
  b->progress = now;
  if( ! b->with )
    {
    say( "waiting for the other side" );
    return;
    }
  int64_t part, none;
  a5fill_due( b->fill, &part, &none );
  say( "filling in: %.1f s of the other side's sound still to come here", (double)( part + none ) / PER_S );
  }

// at the end: what of either side's sound did not get to the other's store, and what to do about it. nothing is
// claimed that is not known. memory only, so that a stop is not held up
static void left_over( Both *b )
  {
  const char *name = getenv( "A5TREAM_NAME" );
  uint32_t mine = a5say_blocks( b->say );
  int more = 0;  // something is lacking
  int64_t tail = 0; // and so little of the end that it is only not confirmed yet

  if( ! b->met )
    {
    if( mine )
      say( "NOT COMPLETE: the other side was never here, so it has nothing of this run" );
    else
      say( "nothing was filled in: the other side was never here" );
    more = 1;
    }
  else
    {
    A5FillCount c = a5fill_count( b->fill );
    int64_t part, none;
    a5fill_due( b->fill, &part, &none );

    // the other side's sound, here. what is due and still lacking when all has been asked for is not in the other's
    // store either; what is not due is, when finishing, what the other has made since
    int64_t lacking = c.part + c.none, gone = c.full ? part + none : 0;
    int64_t last = b->o->finish ? c.full ? 0 : part + none : lacking - gone;
    if( gone )
      say( "%.1f s of the other side's sound cannot be had any more: it does not have them either",
           (double)gone / PER_S );
    if( c.known < c.runs )
      {
      say( "NOT COMPLETE: it is not known whether all of the other side's sound is here" );
      more = 1;
      }
    else if( last > ( b->o->finish ? 0 : TAIL ) )
      {
      say( "NOT COMPLETE: of the other side's sound, %.1f s are here at fewer bits and %.1f s are missing",
           (double)c.part / PER_S, (double)c.none / PER_S );
      more = 1;
      }
    else
      tail += last;

    // this side's sound, there
    int64_t left = a5fill_unconfirmed( b->fill );
    if( left < 0 )
      {
      say( "NOT COMPLETE: the other side has not said that it has this side's sound" );
      more = 1;
      }
    else if( left > TAIL )
      {
      say( "NOT COMPLETE: the other side has not confirmed the last %.1f s of this side's sound", (double)left / PER_S );
      more = 1;
      }
    else
      tail += left;

    if( ! b->with )
      {
      say( "NOT COMPLETE: the other side is not there now, and what it may have recorded since is not known" );
      more = 1;
      }

    if( ! more && b->o->finish )
      say( "both stores have everything up to when this began" );
    else if( ! more && tail )
      say( "the stores have all but the last moments: up to %.1f s were still on their way", (double)tail / PER_S );
    else if( ! more )
      say( "both stores have everything" );
    }

  if( ! more && ! tail )
    return;
  const char *what = more ? "to finish" : "to make sure of them";
  if( name )
    say( "%s, with the other side running: a5tream %s --finish", what, name );
  else
    say( "%s, with the other side running: the same again with --finish < /dev/null > /dev/null", what );
  }

/* ------------------------------------------------------------------ the line */

// how it goes, in a line that is written over itself
static void line( Both *b )
  {
  char t[300], when[20], in[60], out[60], send[20] = "idle", fill[40] = "";
  time_words( when, sizeof when );
  a5level_words( &b->mine, in, sizeof in );
  a5level_words( &b->theirs, out, sizeof out );
  A5EarCount c = a5ear_count( b->ear );
  A5FillCount f = a5fill_count( b->fill );
  int64_t part, none, lacking = f.part + f.none;
  if( b->o->finish )
    {
    a5fill_due( b->fill, &part, &none );
    lacking = part + none;
    }

  // less than a second is only on its way
  if( lacking > PER_S )
    snprintf( fill, sizeof fill, "  to fill in %.0f s", (double)lacking / PER_S );
  if( b->quiet < QUIET_TICKS )
    snprintf( send, sizeof send, "%d bit", a5say_depth( b->say ) );
  if( b->ended )
    {
    snprintf( in, sizeof in, "ENDED" );
    snprintf( send, sizeof send, "nothing" );
    }

  if( b->o->finish )
    snprintf( t, sizeof t, "%s  %s%s", when, b->with ? "finishing" : "waiting for the other side", fill );
  else if( ! b->with )
    snprintf( t, sizeof t, "%s  in %s  nobody there: looking for the other side", when, in );
  else
    snprintf( t, sizeof t, "%s  in %s  send %s  hear %d bit %s  gaps %.1f s%s", when, in, send, b->bits, out,
              (double)c.gaps / 5 + (double)c.missing / PER_S, fill );
  a5show_line( t );
  }

/* ------------------------------------------------------------------ the threads */

// the network's thread
static void *network( void *user )
  {
  Both *b = user;
  int64_t told = 0;
  while( ! __atomic_load_n( &b->stop, __ATOMIC_RELAXED ) )
    {
    struct pollfd p[2] = { { b->net.fd, POLLIN, 0 }, { b->wake[0], POLLIN, 0 } };
    poll( p, 2, 2 );
    char junk[64];
    while( read( b->wake[0], junk, sizeof junk ) > 0 )
      {
      }

    int64_t now = now_ms();
    pthread_mutex_lock( &b->lock );
    take_all( b, now );
    take_input( b, now );
    care( b, now );
    if( b->with )
      pace( b, now );
    if( b->net.ctl )
      ctl_poll( b->net.ctl, command, b );
    if( b->o->verbose && now - told >= 1000 )
      {
      tell( b, line_say, 0 );
      told = now;
      }
    if( a5show_is_on() && now - told >= 500 )
      {
      line( b );
      told = now;
      }

    if( b->o->finish )
      progress( b, now );

    // both inputs have ended, or we only finish; and both stores have all
    uint32_t blocks;
    int all = b->with && b->ended && a5fill_other_full( b->fill ) &&
              ( b->o->finish || a5fill_other_ended( b->fill, &blocks ) ) && a5fill_count( b->fill ).full;
    if( ! all )
      b->all_since = 0;
    else if( ! b->all_since )
      {
      b->all_since = now;
      say( "both sides have everything" );
      }
    else if( ( b->o->until_full || b->o->finish ) && now - b->all_since > LINGER_MS )
      stopped = 1;
    pthread_mutex_unlock( &b->lock );
    }
  return NULL;
  }

// one tick out for every tick of time, whatever the network does
static void play( Both *b, FILE *map )
  {
  static const char *name[] = { "wait", "play", "gap", "hold" };
  static int32_t pcm[SAMPLES];
  static unsigned char bytes[TICK_BYTES];
  struct timespec from;
  clock_gettime( CLOCK_MONOTONIC, &from );
  int64_t ticks = b->o->seconds * 5;
  for( int64_t k = 0; ! stopped && ( ! ticks || k < ticks ); k++ )
    {
    if( ! b->o->card )
      until( &from, k * TICK_MS * 1000000 );
    if( stopped )
      break;

    uint32_t tick = 0;
    int missing;
    pthread_mutex_lock( &b->lock );
    A5EarWhat what = a5ear_due( b->ear, pcm, &tick, &missing );
    a5level_add( &b->theirs, pcm, ASP_TICK );
    pthread_mutex_unlock( &b->lock );
    for( int i = 0; i < SAMPLES; i++ )
      asp_st32( bytes + 4 * i, (uint32_t)pcm[i] );
    if( map )
      fprintf( map, "%lld %s %u %d\n", (long long)k, name[what], tick, missing );
    if( write_all( bytes, TICK_BYTES ) )
      break;
    }
  }

// send and hear
int run_both( Options *o )
  {
  Both *b = calloc( 1, sizeof *b );
  pthread_t net, in;
  if( ! b )
    die( "no memory" );
  b->o = o;
  b->source = malloc( (size_t)SOURCE * TICK_BYTES );
  b->ear = a5ear_new();
  b->say = a5say_new();
  if( ! b->source || ! b->ear || ! b->say || pipe2( b->wake, O_NONBLOCK | O_CLOEXEC ) )
    die( "cannot start" );
  FILE *map = o->map[0] ? fopen( o->map, "w" ) : NULL;
  if( o->map[0] && ! map )
    die( "cannot write the --map file" );
  pthread_mutex_init( &b->in, NULL );
  pthread_mutex_init( &b->lock, NULL );
  pthread_cond_init( &b->room, NULL );
  net_open( &b->net, o );

  // our packets are as long as a tunnel lets through. where that is too long, they may be split on the way
  int split = IP_PMTUDISC_DONT;
  setsockopt( b->net.fd, IPPROTO_IP, IP_MTU_DISCOVER, &split, sizeof split );

  b->fill = a5fill_open( o->store, b->net.id );
  if( ! b->fill )
    {
    say( "cannot open the store %s: %s", o->store, errno == EBUSY ? "another program has it" : strerror( errno ) );
    return 2;
    }
  if( o->finish )
    a5fill_finishing( b->fill );
  if( pthread_create( &net, NULL, network, b ) || pthread_create( &in, NULL, reader, b ) )
    die( "cannot start a thread" );
  pthread_detach( in );

  play( b, map );

  pthread_mutex_lock( &b->in );
  __atomic_store_n( &b->stop, 1, __ATOMIC_RELAXED );
  pthread_cond_signal( &b->room );
  pthread_mutex_unlock( &b->in );
  pthread_join( net, NULL );
  if( ! o->quiet )
    tell( b, line_say, 0 );
  left_over( b );
  a5fill_close( b->fill );
  if( map )
    fclose( map );
  a5meet_close( b->net.meet );
  if( b->net.ctl )
    ctl_close( b->net.ctl );
  return 0;
  }
