#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "aspengine.h"
#include "flacio.h"
#include "takefile.h"
#include "aspstore.h"
#include <stdio.h>
#include <unistd.h>

/* --- pcm in memory --- */

typedef struct
  {
  int32_t *p;
  int64_t n, cap;
  int ch;
  } Pcm;

// frame sink: append to a growing buffer in memory
static int pcm_add( const int32_t *pcm, unsigned frames, int ch, void *u )
  {
  Pcm *b = u;
  if( ! b->ch )
    b->ch = ch;
  if( ch != b->ch )
    return -1;

  if( b->n + frames > b->cap )
    {
    int64_t cap = b->cap ? b->cap * 2 : 1 << 16;
    while( cap < b->n + frames )
      cap *= 2;
    int32_t *q = realloc( b->p, (size_t)cap * ch * 4 );
    if( ! q )
      return -1;
    b->p = q;
    b->cap = cap;
    }

  memcpy( b->p + (size_t)b->n * ch, pcm, (size_t)frames * ch * 4 );
  b->n += frames;
  return 0;
  }

// decode a whole FLAC file into memory; the caller frees *pcm
int asp_pcm_load( const char *flac, int32_t **pcm, int64_t *frames, int *channels )
  {
  Pcm b = { NULL, 0, 0, 0 };
  if( asp_flac_decode_frames( flac, pcm_add, &b ) )
    {
    free( b.p );
    return -1;
    }
  *pcm = b.p;
  *frames = b.n;
  *channels = b.ch ? b.ch : 2;
  return 0;
  }

/* largest |sample| of a take: of the channel src, or of all. the recording kept it in the header */
int asp_take_peak( AspStore *s, int64_t id, int src, int64_t *peak )
  {
  AspTake k;
  char path[1200];
  AspHdr h;
  uint32_t pk = 0;
  if( asp_take_get( s, id, &k ) || asp_take_path( s, &k, path, sizeof path ) || asp_take_header( path, &h ) ||
      src >= h.channels )
    return -1;
  for( int i = 0; i < h.channels; i++ )
    if( ( src < 0 || src == i ) && h.peak[i] > pk )
      pk = h.peak[i];
  *peak = pk;
  return 0;
  }

/* --- jobs --- */

/* a job reads its take as a stream, a block at a time, and never holds more than a chip's worth: a take may be hours
   long. frame f of the take lies at tank position pos0 + f (the tank wraps). a take longer than the loop therefore
   reaches each position more than once, a loop-length apart, and a change of level arrives at those a revolution at a
   time rather than all at once: the sum is the same, exactly. */
struct AspJob
  {
  AspTakeR *r;
  int64_t pos0, lo, hi; /* where frame 0 lies in the loop; the frames of the take to move (lo .. hi) */
  int32_t *buf; /* the block, as stored */
  /* the stream offset of each tick met so far, stacked as the take is streamed: tick k starts at offs[k] */
  int64_t *offs;
  int64_t noff, capoff;
  int ch; /* channels as stored */
  int osrc, nsrc; /* a side that is one channel of a take stored with more: which, or -1 for all as they are */
  AspPlace from, to;
  /* the job is a set of cells, a cell being what one lap of the take puts on one chip */
  /* loop frames (0 until the first chip call); frame index of the block the decoder gives next; cells not done;
     frames decoded so far */
  int64_t loop, spos, cells_left, decoded;
  uint32_t chips;
  uint32_t *cnt; /* cells done per chip */
  };

// start a job on a take file: move frames lo to hi from one placement to another
AspJob *asp_job_open( const char *path, int64_t pos0, int64_t lo, int64_t hi, AspPlace from, int osrc, AspPlace to,
                      int nsrc )
  {
  AspTakeR *r = asp_tr_open( path );
  if( ! r )
    return NULL;

  const AspHdr *h = asp_tr_hdr( r );
  if( ! h->finished || osrc >= h->channels || nsrc >= h->channels )
    {
    asp_tr_close( r );
    return NULL;
    }

  AspJob *j = calloc( 1, sizeof *j );
  if( j )
    j->buf = malloc( (size_t)ASP_TICK * h->channels * 4 );
  if( ! j || ! j->buf )
    {
    free( j ? j->buf : NULL );
    free( j );
    asp_tr_close( r );
    return NULL;
    }

  j->r = r;
  j->ch = h->channels;
  j->pos0 = pos0;
  j->lo = lo < 0 ? 0 : lo;
  j->hi = hi < 0 || hi > (int64_t)h->frames ? (int64_t)h->frames : hi;
  j->from = from;
  j->to = to;
  j->osrc = osrc;
  j->nsrc = nsrc;
  return j;
  }

/* a take of the store, through a view: src is the one channel of it that is heard (mono), or -1 for the channels as stored;
   each side has its own */
AspJob *asp_job_take( AspStore *s, int64_t id, int64_t lo, int64_t hi, AspPlace from, int osrc, AspPlace to, int nsrc )
  {
  AspTake k;
  char path[1200];
  AspJob *j = NULL;
  for( int tries = 0; tries < 2 && ! j;
       tries++ ) /* a take on its way to its place may move between asking where it is and opening it */
    {
    if( asp_take_get( s, id, &k ) || asp_take_path( s, &k, path, sizeof path ) )
      return NULL;
    j = asp_job_open( path, k.off * k.rate, lo, hi, from, osrc, to, nsrc );
    }
  return j;
  }

// close the take and free the job
void asp_job_free( AspJob *j )
  {
  if( j )
    {
    asp_tr_close( j->r );
    free( j->buf );
    free( j->offs );
    free( j->cnt );
    free( j );
    }
  }

// frames of the take the job covers
int64_t asp_job_span( const AspJob *j )
  {
  return j->hi - j->lo;
  }

// tank position of the take's first frame
int64_t asp_job_pos0( const AspJob *j )
  {
  return j->pos0;
  }

// 1 if two placements sound the same
int asp_place_eq( AspPlace a, AspPlace b )
  {
  if( a.mixed != b.mixed )
    return 0;
  if( a.mixed )
    return a.gsh == b.gsh && a.pan == b.pan;
  return a.l == b.l && a.r == b.r && a.flip == b.flip;
  }

/* a mixed placement is two shifts: gsh is the gain in bits (+N: every sample left-shifted N bits, louder, saturating
   in the tank; -N: right-shifted N bits, quieter), pan N steps: +N right (the left side N bits quieter and the right side N bits louder), -N left (the mirror). a step is balanced, one shift in each channel; gain and pan are summed per channel, then applied once. no multiplies, no dB. a stereo take's
   pan is kept but does nothing yet. */
// hold a shift within the range of levels
static int clampsh( int v )
  {
  return v < ASP_LEV_MIN ? ASP_LEV_MIN : v > ASP_LEV_MAX ? ASP_LEV_MAX : v;
  }

// the one place gain and pan become the tank's right shifts, left and right
void asp_place_shifts( AspPlace p, int mono, int *sl, int *sr )
  {
  int pan = mono ? p.pan : 0;
  *sl = clampsh( -p.gsh + pan ); /* the tank's levels are right shifts: louder is negative */
  *sr = clampsh( -p.gsh - pan );
  }

// express any placement as gain and pan
void asp_place_to_mix( AspPlace p, int mono, int *gsh, int *pan )
  {
  if( p.mixed )
    {
    *gsh = p.gsh;
    *pan = p.pan;
    return;
    }

  int l = p.l == ASP_LEV_OFF ? ASP_LEV_MAX : p.l, r = p.r == ASP_LEV_OFF ? ASP_LEV_MAX : p.r;

  if( ! mono )
    {
    *gsh = -( l < r ? l : r );
    *pan = 0;
    return;
    }

  *pan = ( l - r ) / 2;
  /* gain is the mean of the two, pan half the difference (an odd difference is kept to within a bit) */
  *gsh = *pan - l;
  }

// add (sign 1) or take away (sign -1) one frame, as placed, to a mix frame
static inline void contrib( const int32_t *p, int ch, int src, AspPlace pl, int sign, int64_t *m )
  {
  int one = ch == 1 || src >= 0; /* a single channel is heard as mono */
  int64_t a = p[src >= 0 ? src : 0], b = one ? a : p[1];
  if( pl.mixed )
    {
    int sl, sr;
    asp_place_shifts( pl, one, &sl, &sr );
    m[0] += sign * asp_level( a, sl );
    m[1] += sign * asp_level( b, sr );
    return;
    }
  int64_t s0 = pl.flip ? b : a, s1 = pl.flip ? a : b;
  m[0] += sign * asp_level( s0, pl.l );
  m[1] += sign * asp_level( s1, pl.r );
  }

// the job's two placements and source channels
void asp_job_places( const AspJob *j, AspPlace *from, AspPlace *to, int *from_src, int *to_src )
  {
  *from = j->from;
  *to = j->to;
  *from_src = j->osrc;
  *to_src = j->nsrc;
  }

/* --- a job, chip by chip ---
   chip k of a loop of `loop` frames holds positions [k * TICK, k * TICK + cf), cf = TICK, or what is left for the last. frame f of the
   take lies at loop position pos0 + f. relative to the part asked for (frame lo is rel 0, span = hi - lo frames), the first frame of
   chip k comes round at rel r, r + loop, r + 2 loop ...; a cell is chip k's cf frames at one of those, cut to [0, span). if r + cf > loop
   the chip's frames at r - loop are partly in the take too: that cell comes first. the job is done when every cell is. */

// where the take's cells fall on chip k: first rel position, chip frames, first cell and cell count
static void cell_of( const AspJob *j, uint32_t k, int64_t *r, int64_t *cf, int *first, int64_t *tot )
  {
  int64_t loop = j->loop, span = j->hi - j->lo, q = ( ( ( j->pos0 + j->lo ) % loop ) + loop ) % loop;
  *cf = k + 1 == j->chips ? loop - (int64_t)k * ASP_TICK : ASP_TICK;
  *r = ( ( (int64_t)k * ASP_TICK - q ) % loop + loop ) % loop;
  *first = *r + *cf > loop ? -1 : 0;
  int64_t s = span - *r - *first * loop; /* frames of the take beyond the first cell's start */
  *tot = span > 0 && s > 0 ? ( s + loop - 1 ) / loop : 0;
  }

// set the job up for a loop length, counting its cells; -1 if set up for another
static int chip_init( AspJob *j, int64_t loop )
  {
  if( j->loop )
    return loop == j->loop ? 0 : -1;
  if( loop < 1 )
    return -1;

  j->loop = loop;
  j->chips = (uint32_t)( ( loop + ASP_TICK - 1 ) / ASP_TICK );
  j->cnt = calloc( j->chips, sizeof *j->cnt );
  if( ! j->cnt )
    {
    j->loop = 0;
    return -1;
    }

  for( uint32_t k = 0; k < j->chips; k++ )
    {
    int64_t r, cf, tot;
    int f;
    cell_of( j, k, &r, &cf, &f, &tot );
    j->cells_left += tot;
    }
  return 0;
  }

/* one block (a tick) from the decoder, at j->spos; stacks its offset the first time it is met */
static int blk( AspJob *j, int32_t *out )
  {
  int64_t t = j->spos / ASP_TICK;
  if( t == j->noff )
    {
    int64_t at = asp_tr_tell( j->r );
    if( at < 0 )
      return -1;
    if( j->noff == j->capoff )
      {
      int64_t *o = realloc( j->offs, (size_t)( j->capoff ? 2 * j->capoff : 256 ) * sizeof *o );
      if( ! o )
        return -1;
      j->offs = o;
      j->capoff = j->capoff ? 2 * j->capoff : 256;
      }
    j->offs[j->noff++] = at;
    }

  int n = 0, g;
  while( n < ASP_TICK && ( g = asp_tr_get( j->r, out + (size_t)n * j->ch, (unsigned)( ASP_TICK - n ) ) ) > 0 )
    n += g;
  if( n == 0 || asp_tr_errors( j->r ) )
    return -1; /* ended before the frames its header counts, or a damaged block */

  j->spos = ( t + 1 ) * ASP_TICK;
  j->decoded += n;
  return n;
  }

/* make the next block the decoder gives tick a: seek to its stacked offset, or stream on (stacking) from the furthest met */
static int to_tick( AspJob *j, int64_t a )
  {
  if( a < j->noff )
    {
    if( j->spos != a * ASP_TICK )
      {
      if( asp_tr_seek( j->r, j->offs[a] ) )
        return -1;
      j->spos = a * ASP_TICK;
      }
    return 0;
    }
  if( j->spos != j->noff * ASP_TICK ) /* behind the furthest: read on to it */
    {
    if( asp_tr_seek( j->r, j->offs[j->noff - 1] ) )
      return -1;
    j->spos = ( j->noff - 1 ) * ASP_TICK;
    if( blk( j, j->buf ) < 0 )
      return -1;
    }
  while( j->spos / ASP_TICK < a )
    if( blk( j, j->buf ) < 0 )
      return -1;
  return 0;
  }

/* n frames of the take from frame f0, as stored */
static int fetch( AspJob *j, int64_t f0, int64_t n, int32_t *dst )
  {
  int64_t off = f0 % ASP_TICK;
  for( int64_t t = f0 / ASP_TICK; n > 0; t++, off = 0 )
    {
    if( to_tick( j, t ) )
      return -1;
    int g = blk( j, j->buf );
    if( g < 0 || g <= off )
      return -1;
    int64_t k = g - off < n ? g - off : n;
    memcpy( dst, j->buf + off * j->ch, (size_t)k * j->ch * 4 );
    dst += k * j->ch;
    n -= k;
    }
  return 0;
  }

// apply the job's next cell on chip k to the chip's mix; 1 when every cell is done, -1 failed
int asp_job_chip( AspJob *j, int64_t loop, uint32_t k, int64_t *mix, int64_t *cost )
  {
  int64_t before = j->decoded, r, cf, tot;
  int first;

  if( chip_init( j, loop ) || k >= j->chips )
    return -1;

  cell_of( j, k, &r, &cf, &first, &tot );
  if( j->cnt[k] < tot )
    {

    int64_t o = r + ( first + (int64_t)j->cnt[k] ) * loop, span = j->hi - j->lo;
    int64_t a = o < 0 ? 0 : o, b = o + cf < span ? o + cf : span, n = b - a;
    int32_t *pcm = n > 0 ? malloc( (size_t)n * j->ch * 4 ) : NULL;
    if( n <= 0 || ! pcm || fetch( j, j->lo + a, n, pcm ) )
      {
      free( pcm );
      return -1;
      }

    for( int64_t i = 0; i < n; i++ )
      {
      const int32_t *p = pcm + i * j->ch;
      int64_t *m = mix + 2 * ( a - o + i );
      contrib( p, j->ch, j->osrc, j->from, -1, m );
      contrib( p, j->ch, j->nsrc, j->to, 1, m );
      }

    free( pcm );
    j->cnt[k]++;
    j->cells_left--;
    }

  if( cost )
    *cost += j->decoded - before;
  return j->cells_left == 0 ? 1 : 0;
  }

// mark the cells of n chips from start as already done, when a move is resumed
int asp_job_replay( AspJob *j, int64_t loop, uint32_t start, int64_t n )
  {
  if( chip_init( j, loop ) )
    return -1;
  for( int64_t i = 0; i < n; i++ )
    {
    uint32_t k = (uint32_t)( ( start + i ) % j->chips );
    int64_t r, cf, tot;
    int f;
    cell_of( j, k, &r, &cf, &f, &tot );
    if( j->cnt[k] < tot )
      {
      j->cnt[k]++;
      j->cells_left--;
      }
    }
  return 0;
  }

// cells still to do, or -1
int64_t asp_job_cells_left( const AspJob *j, int64_t loop )
  {
  return j->loop ? j->cells_left : ( chip_init( (AspJob *)j, loop ) ? -1 : j->cells_left );
  }

// 1 if the job still has a cell on chip k
int asp_job_wants( AspJob *j, int64_t loop, uint32_t k )
  {
  int64_t r, cf, tot;
  int f;
  if( chip_init( j, loop ) || k >= j->chips )
    return 0;
  cell_of( j, k, &r, &cf, &f, &tot );
  return j->cnt[k] < tot;
  }

// the chip holding the first frame of the part asked for
uint32_t asp_job_first_chip( AspJob *j, int64_t loop )
  {
  return chip_init( j, loop ) ? 0 : (uint32_t)( ( ( ( j->pos0 + j->lo ) % loop + loop ) % loop ) / ASP_TICK );
  }

/* do one chip of a closed tank: every begun job that has a cell there takes it, and the chip is written back whole.
   a chip no job wants is left alone, unless must says to write it anyway */
static int walk_chip( AspTank *t, AspJob **jobs, const char *begun, int n, uint32_t k, uint64_t seq, int must )
  {
  int64_t mix[2 * ASP_TICK], loop = asp_tank_frames( t );
  AspChipHead h;
  int wanted = must;

  for( int i = 0; i < n && ! wanted; i++ )
    wanted = begun[i] && asp_job_wants( jobs[i], loop, k );
  if( ! wanted )
    return 0;

  if( asp_tank_chip_read( t, k, &h, mix ) )
    return -1;

  for( int i = 0; i < n; i++ )
    if( begun[i] && asp_job_wants( jobs[i], loop, k ) && asp_job_chip( jobs[i], loop, k, mix, NULL ) < 0 )
      return -1;

  h.f.seq = seq;
  return asp_tank_chip_write( t, k, &h, mix );
  }

/* run jobs to the end on a tank nobody is playing. all of them are done in one walk of the chips; each begins at the chip
   its take starts on, so its file is read forward, and the walk goes round again only for what is left: takes that wrap,
   or are longer than the loop */
int asp_jobs_run( AspTank *t, AspJob **jobs, int n, uint64_t seq )
  {
  int64_t loop = asp_tank_frames( t ), left = 0;
  uint32_t chips = asp_tank_chips( t );
  char *begun = calloc( (size_t)n + 1, 1 );
  int rc = begun ? 0 : -1, first = 1;

  while( ! rc && ( first || left ) )
    {
    for( uint32_t k = 0; ! rc && k < chips; k++ )
      {
      for( int i = 0; i < n; i++ )
        if( asp_job_first_chip( jobs[i], loop ) == k )
          begun[i] = 1;
      rc = walk_chip( t, jobs, begun, n, k, seq, first );
      }

    first = 0;
    left = 0;
    for( int i = 0; ! rc && i < n; i++ )
      {
      int64_t cells = asp_job_cells_left( jobs[i], loop );
      if( cells < 0 )
        rc = -1;
      left += cells;
      }
    }

  free( begun );
  return rc ? -1 : 0;
  }

// move a take of the store from one placement to another, all at once
int asp_move_take( AspTank *t, AspStore *s, int64_t id, int src, int64_t lo, int64_t hi, AspPlace from, AspPlace to )
  {
  AspJob *j = asp_job_take( s, id, lo, hi, from, src, to, src );
  if( ! j )
    return -1;
  int rc = asp_jobs_run( t, &j, 1, (uint64_t)asp_log_last( s ) );
  asp_job_free( j );
  return rc;
  }

// a level as written in a state: a number, or off
static int lev_of( const char *s, const char *end )
  {
  char b[16];
  int n = 0;
  for( ; s < end && n < 15; s++ )
    if( ! isspace( (unsigned char)*s ) && *s != '"' )
      b[n++] = *s;
  b[n] = 0;
  if( ! n || ! strcmp( b, "-" ) || ! strcmp( b, "null" ) || ! strcmp( b, "off" ) )
    return ASP_LEV_OFF;
  return atoi( b );
  }

// the number after key in a JSON string, or dflt
static int64_t num_after( const char *j, const char *key, int64_t dflt )
  {
  const char *p = strstr( j, key );
  if( ! p )
    return dflt;
  p += strlen( key );
  if( *p == '"' )
    p++;
  return ( isdigit( (unsigned char)*p ) || *p == '-' ) ? atoll( p ) : dflt;
  }

// read a take's state JSON into an AspTakeState
void asp_parse_state( const char *j, AspTakeState *st )
  {
  const char *p;
  strcpy( st->status, "legacy" );
  st->l = st->r = 0;
  st->flip = st->mono = st->src = 0;
  st->gone = 0;
  st->peak = -1;
  st->len = -1;
  st->gsh = st->pan = st->mixed = 0;

  if( ( p = strstr( j, "\"status\":\"" ) ) )
    {
    int n = 0;
    p += 10;
    while( *p && *p != '"' && n < 7 )
      st->status[n++] = *p++;
    st->status[n] = 0;
    }

  if( ( p = strstr( j, "\"lev\":[" ) ) )
    {
    const char *c = strchr( p, ',' ), *e = strchr( p, ']' );
    if( c && e && c < e )
      {
      st->l = lev_of( p + 7, c );
      st->r = lev_of( c + 1, e );
      }
    }

  st->gone = num_after( j, "\"gone\":", 0 );
  st->flip = (int)num_after( j, "\"flip\":", 0 );
  st->mono = (int)num_after( j, "\"mono\":", 0 );
  st->src = (int)num_after( j, "\"src\":", 0 );
  st->peak = num_after( j, "\"peak\":", -1 );
  st->len = num_after( j, "\"len\":", -1 );
  st->mixed = (int)num_after( j, "\"mixed\":", 0 );
  st->gsh = (int)num_after( j, "\"gsh\":", 0 );
  st->pan = (int)num_after( j, "\"pan\":", 0 );
  }

typedef struct
  {
  int64_t id;
  AspTakeState st;
  } Ent;

typedef struct
  {
  Ent *e;
  int n, cap;
  } List;

// state callback: gather every take's parsed state into a list
static void collect( int64_t id, const char *json, void *u )
  {
  List *l = u;
  if( l->n == l->cap )
    {
    l->cap = l->cap ? 2 * l->cap : 64;
    l->e = realloc( l->e, l->cap * sizeof *l->e );
    }
  l->e[l->n].id = id;
  asp_parse_state( json, &l->e[l->n].st );
  l->n++;
  }

#define REBUILD_JOBS 32 /* takes put back in one walk of the loop: each holds a file open */

// run the jobs gathered so far, and free them; rc is passed on if it already says something failed
static int run_batch( AspTank *t, AspJob **jobs, int *n, uint64_t seq, int rc )
  {
  if( ! rc && *n )
    rc = asp_jobs_run( t, jobs, *n, seq );
  for( int i = 0; i < *n; i++ )
    asp_job_free( jobs[i] );
  *n = 0;
  return rc;
  }

// clear a closed tank and put back every take as the log had it at upto
int asp_rebuild( AspTank *t, AspStore *s, int64_t upto )
  {
  List l = { 0 };
  AspJob *jobs[REBUILD_JOBS];
  int n = 0;
  uint64_t seq = (uint64_t)( upto < 0 ? asp_log_last( s ) : upto );

  int rc = asp_fold( s, upto, collect, &l );
  if( ! rc )
    rc = asp_tank_clear( t );

  for( int i = 0; ! rc && i < l.n; i++ )
    {
    AspTakeState *st = &l.e[i].st;
    AspTake k;

    if( l.e[i].id == 0 || ! strcmp( st->status, "off" ) )
      continue; /* take 0 holds settings, not a take; or not in the loop */
    if( asp_take_get( s, l.e[i].id, &k ) )
      continue; /* a state with no take: one a dead run never got to store (see a5recover) */

    int src = st->mono ? st->src : -1;
    AspPlace to = { st->l, st->r, st->flip, st->gsh, st->pan, st->mixed };
    jobs[n] = asp_job_take( s, l.e[i].id, st->gone, -1, ASP_PLACE_OFF, src, to, src );
    if( ! jobs[n] )
      rc = -1;
    else if( ++n == REBUILD_JOBS )
      rc = run_batch( t, jobs, &n, seq, rc );
    }

  rc = run_batch( t, jobs, &n, seq, rc );
  free( l.e );
  return rc;
  }

/* the moves a killed run left half done are done by making the loop anew: each take is given the state its move was bringing, and the
   list is empty. (left there, the next run would do the rest of each move to a loop that never had the first part) */
static int settle_moves( AspStore *s )
  {
  AspMove m;

  while( asp_moves_list( s, &m, 1 ) == 1 )
    {
    if( m.state[0] && asp_take_set_state( s, m.take, m.state, "rebuild", -1 ) < 0 )
      return -1;
    if( asp_move_done( s, m.id ) )
      return -1;
    }
  return 0;
  }

/* the loop file made anew from the store */
int asp_rebuild_file( AspStore *s, const char *path, char *err, int errn )
  {
  const char *d = asp_descriptor( s ), *p = d ? strstr( d, "\"loop\":" ) : NULL;
  long long frames = p ? atoll( p + 7 ) : 0;
  if( frames <= 0 )
    {
    snprintf( err, errn, "no loop length in the session" );
    return -1;
    }
  unlink( path );
  AspTank *t = asp_tank_create( path, frames, 48000, err, errn );
  if( ! t )
    return -1;
  asp_tank_bind( t, asp_session_id( s ) );
  int rc = settle_moves( s );
  if( ! rc )
    rc = asp_rebuild( t, s, -1 );
  asp_tank_close( t );
  if( rc )
    snprintf( err, errn, "rebuild failed" );
  return rc ? -1 : 0;
  }
