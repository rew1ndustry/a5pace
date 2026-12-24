#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aspjson.h"

// where the value of a key begins, past what opens it ("" or "\"" or "["); NULL when it is not there
static const char *value_of( const char *j, const char *key, const char *open )
  {
  char k[64];
  snprintf( k, sizeof k, "\"%s\":%s", key, open );
  const char *p = strstr( j, k );
  return p ? p + strlen( k ) : NULL;
  }

// the whole number at key, which may be in quotes
int64_t asp_json_int( const char *j, const char *key, int64_t d )
  {
  const char *p = value_of( j, key, "" );
  if( ! p )
    return d;

  while( isspace( (unsigned char)*p ) )
    p++;
  if( *p == '"' )
    p++;

  return ( isdigit( (unsigned char)*p ) || *p == '-' ) ? atoll( p ) : d;
  }

// the number with decimals at key
double asp_json_real( const char *j, const char *key, double d )
  {
  const char *p = value_of( j, key, "" );
  return p ? atof( p ) : d;
  }

// copy the string at key, cut to fit; out is left alone when there is none
int asp_json_str( const char *j, const char *key, char *out, size_t n )
  {
  const char *p = value_of( j, key, "\"" );
  if( ! p )
    return 0;

  size_t l = strcspn( p, "\"" );
  if( l >= n )
    l = n - 1;
  memcpy( out, p, l );
  out[l] = 0;
  return 1;
  }

// is the string at key exactly val
int asp_json_is( const char *j, const char *key, const char *val )
  {
  const char *p = value_of( j, key, "\"" );
  size_t l = strlen( val );
  return p && ! strncmp( p, val, l ) && p[l] == '"';
  }

// the greater of a pair of numbers
double asp_json_louder( const char *j, const char *key )
  {
  const char *p = value_of( j, key, "[" );
  if( ! p )
    return 0;

  double a = atof( p );
  const char *c = strchr( p, ',' );
  double b = c ? atof( c + 1 ) : a;
  return a > b ? a : b;
  }
