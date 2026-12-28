/* one tick of sound <-> bytes, see a5chunk.h */
#include <stdlib.h>
#include <string.h>
#include "a5chunk.h"
#include "aspchip.h"
#include "codec.h"
#include "plat.h"

#define SAMPLES ( ASP_TICK * A5CHUNK_CH )

struct A5Chunk
  {
  unsigned char *out;
  size_t len;
  int32_t pcm[SAMPLES];
  };

typedef struct
  {
  const unsigned char *p;
  size_t n;
  } Bytes;

// the codec's bytes: its header is not sent, a tick is one block
static int sink( const unsigned char *b, size_t n, unsigned samples, uint32_t frame, void *user )
  {
  A5Chunk *c = user;
  (void)frame;
  if( ! samples )
    return 0;
  if( c->len + n > A5CHUNK_BYTES )
    return -1;
  memcpy( c->out + c->len, b, n );
  c->len += n;
  return 0;
  }

// bytes for the decoder
static int source( unsigned char *b, size_t *n, void *user )
  {
  Bytes *s = user;
  if( *n > s->n )
    *n = s->n;
  memcpy( b, s->p, *n );
  s->p += *n;
  s->n -= *n;
  return 0;
  }

// crc of a tick, the same on any host
static uint32_t sound_crc( const int32_t *pcm )
  {
  unsigned char b[4096];
  uint32_t crc = 0;
  for( int i = 0; i < SAMPLES; )
    {
    int n = 0;
    while( n < 4096 && i < SAMPLES )
      {
      asp_st32( b + n, (uint32_t)pcm[i++] );
      n += 4;
      }
    crc = asp_crc32( crc, b, (size_t)n );
    }
  return crc;
  }

// make the coder
A5Chunk *a5chunk_new( void )
  {
  return calloc( 1, sizeof( A5Chunk ) );
  }

// free it
void a5chunk_free( A5Chunk *c )
  {
  free( c );
  }

// count the bits the peak uses, sign included
int a5chunk_shift( const int32_t *pcm, int depth, int floor )
  {
  uint32_t any = 0;
  int bits = 1;
  for( int i = 0; i < SAMPLES; i++ )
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

// clear the low bits and code. an encoder for each tick: libFLAC keeps a block back until it sees a sample of the
// next, and only the end makes it let go
size_t a5chunk_code( A5Chunk *c, const int32_t *pcm, int shift, unsigned char *out, uint32_t *crc )
  {
  uint32_t keep = ~0u << shift;
  for( int i = 0; i < SAMPLES; i++ )
    c->pcm[i] = (int32_t)( (uint32_t)pcm[i] & keep );

  c->out = out;
  c->len = 0;
  AspEnc *e = asp_enc_new( A5CHUNK_CH, 48000, ASP_TICK, 0, sink, c );
  int bad = ! e || asp_enc_put( e, c->pcm, ASP_TICK );
  if( e && asp_enc_end( e ) )
    bad = 1;
  *crc = sound_crc( c->pcm );
  return bad ? 0 : c->len;
  }

// decode and check
int a5chunk_decode( const unsigned char *p, size_t n, uint32_t crc, int32_t *pcm )
  {
  Bytes s = { p, n };
  AspDec *d = asp_dec_new( A5CHUNK_CH, source, &s );
  unsigned have = 0;
  while( d && have < ASP_TICK )
    {
    int k = asp_dec_get( d, pcm + have * A5CHUNK_CH, ASP_TICK - have );
    if( k <= 0 )
      break;
    have += (unsigned)k;
    }
  asp_dec_free( d );

  if( have == ASP_TICK && sound_crc( pcm ) == crc )
    return 0;
  memset( pcm, 0, SAMPLES * 4 );
  return -1;
  }
