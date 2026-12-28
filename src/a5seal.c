/* ChaCha20-Poly1305 and the keys, see a5seal.h. written from RFC 8439; tests/test_seal.c holds it to the RFC's own
   examples */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a5seal.h"
#include "aspstore.h"
#include "plat.h"

#define ROUNDS 20000

// sha-256 as bytes
static void sha( const void *p, size_t n, unsigned char out[32] )
  {
  char hex[65];
  asp_sha256_buf( p, n, hex );
  for( int i = 0; i < 32; i++ )
    {
    unsigned v = 0;
    sscanf( hex + 2 * i, "%2x", &v );
    out[i] = (unsigned char)v;
    }
  }

// HMAC with SHA-256 (RFC 2104). the message is at most 256 bytes
static void hmac( const unsigned char *key, size_t nkey, const void *msg, size_t n, unsigned char out[32] )
  {
  unsigned char k[64] = { 0 }, b[64 + 256], o[64 + 32];
  if( nkey > 64 )
    sha( key, nkey, k );
  else
    memcpy( k, key, nkey );

  if( n > 256 )
    n = 256;

  for( int i = 0; i < 64; i++ )
    {
    b[i] = k[i] ^ 0x36;
    o[i] = k[i] ^ 0x5c;
    }

  memcpy( b + 64, msg, n );
  sha( b, 64 + n, o + 64 );
  sha( o, sizeof o, out );
  }

// PBKDF2, one block
void a5seal_room( const char *room, const char *password, unsigned char key[A5SEAL_KEY] )
  {
  unsigned char salt[256], u[32];
  int n = snprintf( (char *)salt, 200, "a5tream 1 %s", room );
  if( n > 199 )
    n = 199;
  memcpy( salt + n, "\0\0\0\1", 4 );

  hmac( (const unsigned char *)password, strlen( password ), salt, (size_t)n + 4, u );
  memcpy( key, u, 32 );

  for( int i = 1; i < ROUNDS; i++ )
    {
    hmac( (const unsigned char *)password, strlen( password ), u, 32, u );
    for( int k = 0; k < 32; k++ )
      key[k] ^= u[k];
    }
  }

// a key made from another
void a5seal_sub( const unsigned char key[A5SEAL_KEY], const char *label, const void *data, size_t n,
                 unsigned char out[A5SEAL_KEY] )
  {
  unsigned char m[256];
  size_t l = strlen( label ) + 1;
  if( n > 128 )
    n = 128;
  if( l > 100 )
    l = 100;
  memcpy( m, label, l );
  memcpy( m + l, data, n );
  hmac( key, 32, m, l + n, out );
  }

// from the system
int a5seal_random( void *p, size_t n )
  {
  FILE *f = fopen( "/dev/urandom", "rb" );
  if( ! f )
    return -1;
  size_t got = fread( p, 1, n, f );
  fclose( f );
  return got == n ? 0 : -1;
  }

// rotate left
static uint32_t rol( uint32_t v, int n )
  {
  return v << n | v >> ( 32 - n );
  }

// a quarter round
static void quarter( uint32_t *s, int a, int b, int c, int d )
  {
  s[a] += s[b];
  s[d] = rol( s[d] ^ s[a], 16 );
  s[c] += s[d];
  s[b] = rol( s[b] ^ s[c], 12 );
  s[a] += s[b];
  s[d] = rol( s[d] ^ s[a], 8 );
  s[c] += s[d];
  s[b] = rol( s[b] ^ s[c], 7 );
  }

// 64 bytes of key stream
static void block( const unsigned char *key, uint64_t number, uint32_t counter, unsigned char out[64] )
  {
  uint32_t s[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 }, w[16];
  for( int i = 0; i < 8; i++ )
    s[4 + i] = asp_ld32( key + 4 * i );
  s[12] = counter;
  s[13] = 0;
  s[14] = (uint32_t)number;
  s[15] = (uint32_t)( number >> 32 );
  memcpy( w, s, sizeof w );

  for( int i = 0; i < 10; i++ )
    {
    quarter( w, 0, 4, 8, 12 );
    quarter( w, 1, 5, 9, 13 );
    quarter( w, 2, 6, 10, 14 );
    quarter( w, 3, 7, 11, 15 );
    quarter( w, 0, 5, 10, 15 );
    quarter( w, 1, 6, 11, 12 );
    quarter( w, 2, 7, 8, 13 );
    quarter( w, 3, 4, 9, 14 );
    }

  for( int i = 0; i < 16; i++ )
    asp_st32( out + 4 * i, w[i] + s[i] );
  }

// add the key stream, from block 1
static void stream( const unsigned char *key, uint64_t number, unsigned char *buf, size_t n )
  {
  unsigned char k[64];
  uint32_t counter = 1;
  while( n )
    {
    size_t m = n < 64 ? n : 64;
    block( key, number, counter++, k );
    for( size_t i = 0; i < m; i++ )
      buf[i] ^= k[i];
    buf += m;
    n -= m;
    }
  }

typedef struct
  {
  uint32_t r[5], h[5];
  } Poly;

// one block of 16 bytes into the sum, five limbs of 26 bits
static void poly_block( Poly *p, const unsigned char b[16] )
  {
  uint32_t *h = p->h, *r = p->r;
  uint64_t d[5], c = 0;
  h[0] += asp_ld32( b ) & 0x3ffffff;
  h[1] += ( asp_ld32( b + 3 ) >> 2 ) & 0x3ffffff;
  h[2] += ( asp_ld32( b + 6 ) >> 4 ) & 0x3ffffff;
  h[3] += ( asp_ld32( b + 9 ) >> 6 ) & 0x3ffffff;
  h[4] += asp_ld32( b + 12 ) >> 8 | 1u << 24;

  for( int i = 0; i < 5; i++ )
    {
    d[i] = 0;
    for( int k = 0; k < 5; k++ )
      d[i] += (uint64_t)h[k] * ( k <= i ? r[i - k] : 5 * r[5 + i - k] );
    }

  for( int i = 0; i < 5; i++ )
    {
    d[i] += c;
    h[i] = (uint32_t)d[i] & 0x3ffffff;
    c = d[i] >> 26;
    }

  h[0] += (uint32_t)( c * 5 );
  h[1] += h[0] >> 26;
  h[0] &= 0x3ffffff;
  }

// bytes, filled up with zeros to whole blocks, as the RFC's sealed form wants
static void poly_add( Poly *p, const unsigned char *b, size_t n )
  {
  while( n )
    {
    unsigned char t[16] = { 0 };
    size_t m = n < 16 ? n : 16;
    memcpy( t, b, m );
    poly_block( p, t );
    b += m;
    n -= m;
    }
  }

// the proof of a message
static void prove( const unsigned char *key, uint64_t number, const void *clear, size_t nclear,
                   const unsigned char *buf, size_t n, unsigned char tag[16] )
  {
  unsigned char k[64], len[16];
  Poly p;
  memset( &p, 0, sizeof p );
  block( key, number, 0, k );
  p.r[0] = asp_ld32( k ) & 0x3ffffff;
  p.r[1] = ( asp_ld32( k + 3 ) >> 2 ) & 0x3ffff03;
  p.r[2] = ( asp_ld32( k + 6 ) >> 4 ) & 0x3ffc0ff;
  p.r[3] = ( asp_ld32( k + 9 ) >> 6 ) & 0x3f03fff;
  p.r[4] = ( asp_ld32( k + 12 ) >> 8 ) & 0x00fffff;

  poly_add( &p, clear, nclear );
  poly_add( &p, buf, n );
  asp_st64( len, nclear );
  asp_st64( len + 8, n );
  poly_block( &p, len );

  uint32_t *h = p.h, g[5], c = 0;
  for( int turn = 0; turn < 2; turn++ )
    {
    for( int i = 0; i < 5; i++ )
      {
      h[i] += c;
      c = h[i] >> 26;
      h[i] &= 0x3ffffff;
      }
    c *= 5;
    }
  h[0] += c;

  // take the prime away if the sum is not below it
  c = 5;
  for( int i = 0; i < 5; i++ )
    {
    g[i] = h[i] + c;
    c = g[i] >> 26;
    g[i] &= 0x3ffffff;
    }
  uint32_t mask = 0 - c;
  for( int i = 0; i < 5; i++ )
    h[i] = ( h[i] & ~mask ) | ( g[i] & mask );

  uint32_t w[4] = { h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8 };
  uint64_t f = 0;
  for( int i = 0; i < 4; i++ )
    {
    f += (uint64_t)w[i] + asp_ld32( k + 16 + 4 * i );
    asp_st32( tag + 4 * i, (uint32_t)f );
    f >>= 32;
    }
  }

// seal and prove
void a5seal_lock( const unsigned char key[A5SEAL_KEY], uint64_t number, const void *clear, size_t nclear,
                  unsigned char *buf, size_t n, unsigned char tag[A5SEAL_TAG] )
  {
  stream( key, number, buf, n );
  prove( key, number, clear, nclear, buf, n, tag );
  }

// check the proof, then unseal
int a5seal_open( const unsigned char key[A5SEAL_KEY], uint64_t number, const void *clear, size_t nclear,
                 unsigned char *buf, size_t n, const unsigned char tag[A5SEAL_TAG] )
  {
  unsigned char t[16], diff = 0;
  prove( key, number, clear, nclear, buf, n, t );
  for( int i = 0; i < 16; i++ )
    diff |= t[i] ^ tag[i];
  if( diff )
    return -1;

  stream( key, number, buf, n );
  return 0;
  }
