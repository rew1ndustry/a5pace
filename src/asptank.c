#include <stdlib.h>
#include <string.h>
#include "asptank.h"
#include "plat.h"

#include "aspchip.h"

#define HEAD ASP_CHIP_HEAD
#define BLK ASP_TICK
#define STRIDE ( HEAD + BLK * 16 )

/* The file is chips back to back (aspchip.h): each is a header then ASP_TICK frames, the last one fewer.
   Three handles on it, all unbuffered, so that none ever sees another's stale read-ahead and the stream never seeks:
   f for random access (get, restamp), rf the stream's reader, wf the stream's writer. The one seek in a lap is
   the wrap from the last chip back to the first. */
struct AspTank
  {
  FILE *f, *rf, *wf;
  char path[1024];
  int64_t frames;
  uint32_t chips;
  int rate;
  uint64_t iter, peak, seq;
  unsigned char session[32];
  int64_t rnext, wnext; /* the chip each stream handle is at, -1 if not known */
  unsigned char *cb; /* one chip, for the stream */
  };

// put "message: path" in the caller's error buffer, if it gave one
static void say( char *err, int n, const char *m, const char *path )
  {
  if( err )
    snprintf( err, n, "%s: %s", m, path );
  }

// value of a hex digit, or -1
static int hexval( int c )
  {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
  }

// frames in chip k; only the last may be short
static int64_t cframes( const AspTank *t, uint32_t k )
  {
  return k + 1 == t->chips ? t->frames - (int64_t)k * BLK : BLK;
  }

// file offset of chip k
static int64_t coff( uint32_t k )
  {
  return (int64_t)k * STRIDE;
  }

// set the header fields that follow from the tank and the chip number
static void head_fill( const AspTank *t, AspChipHead *h, uint32_t k )
  {
  h->f.index = k;
  h->f.chips = t->chips;
  h->f.frames = (uint32_t)cframes( t, k );
  h->f.rate = (uint32_t)t->rate;
  memcpy( h->f.session, t->session, 32 );
  }

/* a chip's header out of the file by the random handle */
static int head_get( AspTank *t, uint32_t k, AspChipHead *h )
  {
  unsigned char b[HEAD];
  if( ASP_FSEEK( t->f, coff( k ), SEEK_SET ) || fread( b, 1, HEAD, t->f ) != HEAD )
    return -1;
  return asp_chip_unpack( b, h, NULL ) ? -1 : 0;
  }

// write a chip's header by the random handle
static int head_put( AspTank *t, uint32_t k, const AspChipHead *h )
  {
  unsigned char b[HEAD];
  asp_chip_pack( h, b );
  if( ASP_FSEEK( t->f, coff( k ), SEEK_SET ) || fwrite( b, 1, HEAD, t->f ) != HEAD )
    return -1;
  return fflush( t->f ) ? -1 : 0;
  }

/* give every chip the tank's current iteration, peak, seq and session (their frames and crc stay) */
static int restamp( AspTank *t )
  {
  for( uint32_t k = 0; k < t->chips; k++ )
    {
    AspChipHead h;
    if( head_get( t, k, &h ) )
      return -1;
    h.f.iter = t->iter;
    h.f.peak = t->peak;
    h.f.seq = t->seq;
    memcpy( h.f.session, t->session, 32 );
    if( head_put( t, k, &h ) )
      return -1;
    }
  return 0;
  }

// an AspTank around an open file, unbuffered
static AspTank *tank_new( const char *path, FILE *f )
  {
  AspTank *t = calloc( 1, sizeof *t );
  t->f = f;
  t->rnext = t->wnext = -1;
  snprintf( t->path, sizeof t->path, "%s", path );
  setvbuf( f, NULL, _IONBF, 0 );
  return t;
  }

// close all three handles and free
static void tank_free( AspTank *t )
  {
  if( ! t )
    return;
  if( t->f )
    fclose( t->f );
  if( t->rf )
    fclose( t->rf );
  if( t->wf )
    fclose( t->wf );
  free( t->cb );
  free( t );
  }

// make a tank of silence, chip by chip
AspTank *asp_tank_create( const char *path, int64_t frames, int rate, char *err, int errn )
  {
  FILE *f = fopen( path, "w+b" );
  if( ! f )
    {
    say( err, errn, "cannot create", path );
    return NULL;
    }

  AspTank *t = tank_new( path, f );
  t->frames = frames;
  t->rate = rate;
  t->chips = (uint32_t)( ( frames + BLK - 1 ) / BLK );

  unsigned char *z = calloc( 1, STRIDE );
  uint32_t full = asp_crc32( 0, z, (size_t)BLK * 16 );

  for( uint32_t k = 0; k < t->chips; k++ )
    {
    AspChipHead h;
    size_t n = (size_t)cframes( t, k ) * 16;
    memset( &h, 0, sizeof h );
    head_fill( t, &h, k );
    h.f.dcrc = n == (size_t)BLK * 16 ? full : asp_crc32( 0, z, n );
    asp_chip_pack( &h, z );
    if( fwrite( z, 1, HEAD + n, f ) != HEAD + n )
      {
      free( z );
      tank_free( t );
      say( err, errn, "write failed", path );
      return NULL;
      }
    memset( z, 0, STRIDE );
    }

  free( z );
  fflush( f );
  return t;
  }

// open a tank, taking its shape from the chip headers and checking every one
AspTank *asp_tank_open( const char *path, char *err, int errn )
  {
  FILE *f = fopen( path, "r+b" );
  unsigned char b[HEAD];
  AspChipHead h;
  if( ! f )
    {
    say( err, errn, "cannot open", path );
    return NULL;
    }

  if( fread( b, 1, HEAD, f ) != HEAD || asp_chip_unpack( b, &h, NULL ) || ASP_FSEEK( f, 0, SEEK_END ) )
    {
    fclose( f );
    say( err, errn, "not a tank (no chip header)", path );
    return NULL;
    }

  int64_t size = ASP_FTELL( f ), full = size / STRIDE, rem = size % STRIDE;
  AspTank *t = tank_new( path, f );
  if( rem && ( rem <= HEAD || ( rem - HEAD ) % 16 ) )
    {
    tank_free( t );
    say( err, errn, "size is not whole chips", path );
    return NULL;
    }
  t->frames = full * BLK + ( rem ? ( rem - HEAD ) / 16 : 0 );
  t->chips = (uint32_t)( full + ( rem ? 1 : 0 ) );
  if( h.f.chips != t->chips || h.f.index != 0 )
    {
    tank_free( t );
    say( err, errn, "size does not match the chip headers", path );
    return NULL;
    }

  t->rate = (int)h.f.rate;
  t->iter = h.f.iter;
  t->peak = h.f.peak;
  t->seq = h.f.seq;
  memcpy( t->session, h.f.session, 32 );

  for( uint32_t k = 0; k < t->chips; k++ )
    {
    if( head_get( t, k, &h ) || h.f.index != k || h.f.chips != t->chips )
      {
      tank_free( t );
      say( err, errn, "bad chip header", path );
      return NULL;
      }
    /* tools before 2026-12-23 marked chips whose crc they had not kept up: played, those would be taken for damage */
    if( h.f.flags & ~ASP_CHIP_FCLIP )
      {
      tank_free( t );
      say( err, errn, "a chip has flags this version does not know", path );
      return NULL;
      }
    }
  return t;
  }

// close the tank
void asp_tank_close( AspTank *t )
  {
  tank_free( t );
  }

// loop length in frames
int64_t asp_tank_frames( AspTank *t )
  {
  return t->frames;
  }

// loop iteration
uint64_t asp_tank_iter( AspTank *t )
  {
  return t->iter;
  }

// peak of the loop
uint64_t asp_tank_peak( AspTank *t )
  {
  return t->peak;
  }

// sample rate
int asp_tank_rate( AspTank *t )
  {
  return t->rate;
  }

// last log event the tank includes
uint64_t asp_tank_seq( AspTank *t )
  {
  return t->seq;
  }

// number of chips
uint32_t asp_tank_chips( AspTank *t )
  {
  return t->chips;
  }

// frames in chip k, or 0 if there is none
int asp_tank_chip_frames( AspTank *t, uint32_t k )
  {
  return k < t->chips ? (int)cframes( t, k ) : 0;
  }

// tie the tank to a session, given as 64 hex digits
int asp_tank_bind( AspTank *t, const char *hex )
  {
  if( strlen( hex ) != 64 )
    return -1;
  for( int i = 0; i < 32; i++ )
    {
    int a = hexval( hex[2 * i] ), b = hexval( hex[2 * i + 1] );
    if( a < 0 || b < 0 )
      return -1;
    t->session[i] = (unsigned char)( a << 4 | b );
    }
  return restamp( t );
  }

// 1 if the tank belongs to that session, or to none
int asp_tank_bound( AspTank *t, const char *hex )
  {
  unsigned char z[32] = { 0 }, want[32];
  if( ! memcmp( t->session, z, 32 ) )
    return 1;
  if( strlen( hex ) != 64 )
    return 0;
  for( int i = 0; i < 32; i++ )
    want[i] = (unsigned char)( hexval( hex[2 * i] ) << 4 | hexval( hex[2 * i + 1] ) );
  return ! memcmp( t->session, want, 32 );
  }

/* the stream: chip k out of the file, header checked, and the frames as mix (2 * frames int64).
   0 good; -1 io or k out of range; -2 bad header; -3 frames do not match their crc */
int asp_tank_chip_read( AspTank *t, uint32_t k, AspChipHead *h, int64_t *mix )
  {
  if( k >= t->chips )
    return -1;

  if( ! t->rf )
    {
    t->rf = fopen( t->path, "rb" );
    if( ! t->rf )
      return -1;
    setvbuf( t->rf, NULL, _IONBF, 0 );
    }
  if( ! t->cb )
    t->cb = malloc( STRIDE );

  size_t n = (size_t)cframes( t, k ) * 16;
  if( t->rnext != (int64_t)k && ASP_FSEEK( t->rf, coff( k ), SEEK_SET ) )
    {
    t->rnext = -1;
    return -1;
    }

  if( fread( t->cb, 1, HEAD + n, t->rf ) != HEAD + n )
    {
    t->rnext = -1;
    return -1;
    }
  t->rnext = k + 1 < t->chips ? (int64_t)k + 1 : -1; /* after the last chip the next read is the wrap seek */

  if( asp_chip_unpack( t->cb, h, NULL ) || h->f.index != k || h->f.chips != t->chips )
    return -2;
  if( asp_crc32( 0, t->cb + HEAD, n ) != h->f.dcrc )
    return -3;

  for( size_t i = 0; i < n / 8; i++ )
    mix[i] = (int64_t)asp_ld64( t->cb + HEAD + 8 * i );
  return 0;
  }

/* chip k into the file in one write. the caller gives iter, pass, seq, peak, out_shift and flags in h;
   index, chips, frames, rate, session and the crcs are set here */
int asp_tank_chip_write( AspTank *t, uint32_t k, const AspChipHead *in, const int64_t *mix )
  {
  AspChipHead h = *in;
  if( k >= t->chips )
    return -1;

  if( ! t->wf )
    {
    t->wf = fopen( t->path, "r+b" );
    if( ! t->wf )
      return -1;
    setvbuf( t->wf, NULL, _IONBF, 0 );
    }
  if( ! t->cb )
    t->cb = malloc( STRIDE );

  size_t n = (size_t)cframes( t, k ) * 16;
  for( size_t i = 0; i < n / 8; i++ )
    asp_st64( t->cb + HEAD + 8 * i, (uint64_t)mix[i] );

  head_fill( t, &h, k );
  h.f.dcrc = asp_crc32( 0, t->cb + HEAD, n );
  asp_chip_pack( &h, t->cb );

  if( t->wnext != (int64_t)k && ASP_FSEEK( t->wf, coff( k ), SEEK_SET ) )
    {
    t->wnext = -1;
    return -1;
    }

  if( fwrite( t->cb, 1, HEAD + n, t->wf ) != HEAD + n || fflush( t->wf ) )
    {
    t->wnext = -1;
    return -1;
    }

  t->wnext = k + 1 < t->chips ? (int64_t)k + 1 : -1;
  return 0;
  }

// read every chip through, changing nothing; -1 at the first that is not good
int asp_tank_check( AspTank *t, char *err, int errn )
  {
  int64_t mix[2 * BLK];
  AspChipHead h;

  for( uint32_t k = 0; k < t->chips; k++ )
    if( asp_tank_chip_read( t, k, &h, mix ) )
      {
      if( err )
        snprintf( err, errn, "chip %u of the loop file is damaged", k );
      return -1;
      }
  return 0;
  }

// zero every chip, and the peak
int asp_tank_clear( AspTank *t )
  {
  static const int64_t zero[2 * BLK];
  AspChipHead h;

  t->peak = 0;
  memset( &h, 0, sizeof h );
  h.f.iter = t->iter;
  h.f.seq = t->seq;

  for( uint32_t k = 0; k < t->chips; k++ )
    if( asp_tank_chip_write( t, k, &h, zero ) )
      return -1;
  return 0;
  }

// read n frames of the loop from pos, wrapping: split at the end of the loop and at every chip
int asp_tank_get( AspTank *t, int64_t pos, int64_t n, int64_t *mix )
  {
  unsigned char buf[BLK * 16];

  pos %= t->frames;
  if( pos < 0 )
    pos += t->frames;

  while( n > 0 )
    {
    uint32_t ck = (uint32_t)( pos / BLK );
    int64_t k = cframes( t, ck ) - pos % BLK;
    if( k > n )
      k = n;

    if( ASP_FSEEK( t->f, coff( ck ) + HEAD + ( pos % BLK ) * 16, SEEK_SET ) ||
        fread( buf, 16, (size_t)k, t->f ) != (size_t)k )
      return -1;
    for( int64_t i = 0; i < 2 * k; i++ )
      mix[i] = (int64_t)asp_ld64( buf + 8 * i );

    mix += 2 * k;
    n -= k;
    pos += k;
    if( pos >= t->frames )
      pos = 0;
    }
  return 0;
  }

// apply a level to a sample: a shift, right is quieter, left is louder; off gives 0
int64_t asp_level( int64_t x, int lev )
  {
  if( lev == ASP_LEV_OFF )
    return 0;
  if( lev >= 0 )
    return x >> lev; /* arithmetic shift, as on every target we build for */
  return x * ( (int64_t)1 << -lev );
  }

// change the level of stereo frames already in a mix
void asp_mix_level( const int32_t *pcm, int64_t n, int64_t *mix, int ol, int orr, int nl, int nr )
  {
  for( int64_t i = 0; i < n; i++ )
    {
    *mix++ += asp_level( pcm[2 * i], nl ) - asp_level( pcm[2 * i], ol );
    *mix++ += asp_level( pcm[2 * i + 1], nr ) - asp_level( pcm[2 * i + 1], orr );
    }
  }

/* the shift that brings a loop of this peak (peak to peak) down to fit 32 bits */
static int fit_shift( uint64_t peak )
  {
  int msb = 0;

  for( uint64_t p = peak | 1; p; p >>= 1 )
    msb++; /* 64 - clz( peak | 1 ) */
  return msb > 30 ? msb - 30 : 0;
  }

/* v held between -top - 1 and top */
static int64_t hold( int64_t v, int64_t top )
  {
  return v > top ? top : v < -top - 1 ? -top - 1 : v;
  }

/* far above any output sample, even after a fade's smallest share of it (1 / ASP_TICK), yet small enough that
   the difference of two of these times ASP_TICK fits 64 bits */
#define FADE_TOP ( ( (int64_t)1 << 48 ) - 1 )

/* one sample on its way from the old shift to the new: frame i (from 1) of n. a straight line between the sample at the
   one shift and at the other, in whole numbers; at i = n it is exactly the sample at the new shift */
static int64_t fade( int64_t sam, int old, int sh, int64_t i, int64_t n )
  {
  int64_t a = hold( sam >> old, FADE_TOP ), b = hold( sam >> sh, FADE_TOP );

  return a + ( b - a ) * i / n;
  }

// make output samples from mix, shifted down by as much as the peak needs; returns the new peak
uint64_t asp_mix_out( uint64_t peak, int32_t *pcm, int64_t n, const int64_t *mix, int *shift )
  {
  int sh = fit_shift( peak ), old = shift ? *shift : sh;
  int64_t min = 0, max = 0;

  for( int64_t i = 0; i < 2 * n; i++ )
    {
    /* steady: exact, as asp4. if the shift has changed, a step of 6 dB or more: fade across this tick */
    int64_t v = old == sh ? mix[i] >> sh : fade( mix[i], old, sh, i / 2 + 1, n );
    v = hold( v, INT32_MAX );
    pcm[i] = (int32_t)v;

    if( i == 0 )
      min = max = v;
    if( v < min )
      min = v;
    else if( v > max )
      max = v;
    }

  if( shift )
    *shift = sh;
  return (uint64_t)( max - min ) > peak ? (uint64_t)( max - min ) : peak;
  }
