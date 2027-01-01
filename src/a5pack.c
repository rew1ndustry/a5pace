/* blocks of sound <-> what one packet carries, see a5pack.h */
#include <string.h>
#include "a5pack.h"
#include "codec.h"

#define SAMPLES ( A5K_BLOCK * A5K_CH )
#define CODED ( A5K_MOST * A5K_BYTES + 4096 ) /* no coded run of blocks is longer */

typedef struct
  {
  unsigned char b[CODED];
  size_t n;
  } Out;

typedef struct
  {
  const unsigned char *p;
  size_t n;
  } In;

// the codec's bytes: its header is not sent
static int sink( const unsigned char *b, size_t n, unsigned samples, uint32_t frame, void *user )
  {
  Out *o = user;
  (void)frame;
  if( ! samples )
    return 0;
  if( o->n + n > sizeof o->b )
    return -1;
  memcpy( o->b + o->n, b, n );
  o->n += n;
  return 0;
  }

// bytes for the decoder
static int source( unsigned char *b, size_t *n, void *user )
  {
  In *s = user;
  if( *n > s->n )
    *n = s->n;
  memcpy( b, s->p, *n );
  s->p += *n;
  s->n -= *n;
  return 0;
  }

// count the bits the peak uses, sign included
int a5pack_shift( const int32_t *pcm, int n, int depth, int floor )
  {
  uint32_t any = 0;
  int bits = 1;
  for( int i = 0; i < n * SAMPLES; i++ )
    any |= (uint32_t)( pcm[i] < 0 ? ~pcm[i] : pcm[i] );
  while( any )
    {
    bits++;
    any >>= 1;
    }

  int shift = bits - depth;
  if( shift < 32 - floor )
    shift = 32 - floor;
  return shift < 0 ? 0 : shift > 31 ? 31 : shift;
  }

// n blocks as one block of the codec
static size_t code( const int32_t *pcm, int n, int shift, Out *o )
  {
  int32_t cut[A5K_MOST * SAMPLES];
  uint32_t keep = ~0u << shift;
  for( int i = 0; i < n * SAMPLES; i++ )
    cut[i] = (int32_t)( (uint32_t)pcm[i] & keep );

  o->n = 0;
  AspEnc *e = asp_enc_new( A5K_CH, 48000, n * A5K_BLOCK, 0, sink, o );
  int bad = ! e || asp_enc_put( e, cut, (unsigned)( n * A5K_BLOCK ) );
  if( e && asp_enc_end( e ) )
    bad = 1;
  return bad ? 0 : o->n;
  }

// one block tells about how many will fit. then fewer until they do
size_t a5pack_sound( const int32_t *pcm, int n, int shift, unsigned char *out, int *took )
  {
  Out o;
  if( n > A5K_MOST )
    n = A5K_MOST;
  *took = 1;
  size_t one = code( pcm, 1, shift, &o );
  if( ! one || one > A5PACK_ROOM )
    return 0;
  memcpy( out, o.b, one );

  // several together take less than each alone, so begin with a few more than that says
  size_t best = one;
  int guess = (int)( A5PACK_ROOM * 5 / 4 / one );
  for( int k = guess < n ? guess : n; k > 1; )
    {
    size_t len = code( pcm, k, shift, &o );
    if( ! len )
      return 0;
    if( len <= A5PACK_ROOM )
      {
      memcpy( out, o.b, len );
      *took = k;
      best = len;
      break;
      }
    int next = (int)( (size_t)k * A5PACK_ROOM / len );
    k = next < k ? next : k - 1;
    }
  return best;
  }

// decode, and see that it is exactly as long as it should be
int a5pack_sound_open( const unsigned char *p, size_t len, int n, int32_t *pcm )
  {
  In s = { p, len };
  if( n < 1 || n > A5K_MOST )
    return -1;
  unsigned have = 0, want = (unsigned)( n * A5K_BLOCK );
  int32_t more[A5K_CH];
  AspDec *d = asp_dec_new( A5K_CH, source, &s );
  while( d && have < want )
    {
    int k = asp_dec_get( d, pcm + have * A5K_CH, want - have );
    if( k <= 0 )
      break;
    have += (unsigned)k;
    }

  int good = d && have == want && asp_dec_get( d, more, 1 ) == 0 && ! asp_dec_errors( d );
  asp_dec_free( d );
  if( good )
    return 0;
  memset( pcm, 0, (size_t)n * A5K_BYTES );
  return -1;
  }

// pack, the first bit in the lowest place of the first byte
size_t a5pack_low( const int32_t *pcm, int n, int from, int to, unsigned char *out )
  {
  int bits = from - to, held = 0;
  uint32_t mask = ( 1u << bits ) - 1;
  uint64_t wait = 0;
  unsigned char *p = out;
  for( int i = 0; i < n * SAMPLES; i++ )
    {
    wait |= (uint64_t)( (uint32_t)pcm[i] >> to & mask ) << held;
    for( held += bits; held >= 8; held -= 8 )
      {
      *p++ = (unsigned char)wait;
      wait >>= 8;
      }
    }
  return (size_t)( p - out );
  }

// and back
int a5pack_low_open( const unsigned char *p, size_t len, int n, int from, int to, int32_t *pcm )
  {
  if( n < 1 || n > A5K_MOST || to < 0 || to >= from || from > 31 || len != A5PACK_LOW( n, from - to ) )
    return -1;
  int bits = from - to, held = 0;
  uint32_t mask = ( 1u << bits ) - 1;
  uint64_t wait = 0;
  for( int i = 0; i < n * SAMPLES; i++ )
    {
    for( ; held < bits; held += 8 )
      wait |= (uint64_t)*p++ << held;
    pcm[i] = (int32_t)( ( (uint32_t)wait & mask ) << to );
    wait >>= bits;
    held -= bits;
    }
  return 0;
  }
