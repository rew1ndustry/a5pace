/* aspjson: picking one value out of the JSON we write ourselves (states, log events, the descriptor, STATE). it is not
   a JSON reader: the first "key": in the text is the one, there is no nesting, and an escape is not undone. */
#ifndef ASPJSON_H
#define ASPJSON_H
#include <stddef.h>
#include <stdint.h>

/* the whole number at key, which may be in quotes; d when the key is not there or its value is not a number */
int64_t asp_json_int( const char *j, const char *key, int64_t d );
/* the same for a value with decimals (never in quotes); d when the key is not there */
double asp_json_real( const char *j, const char *key, double d );
/* copy the string at key into out, cut to fit n bytes: 1. when there is none, out is left as it was: 0 */
int asp_json_str( const char *j, const char *key, char *out, size_t n );
/* is the string at key exactly val */
int asp_json_is( const char *j, const char *key, const char *val );
/* the greater of a pair of numbers, "key":[a,b]; 0 when the key is not there */
double asp_json_louder( const char *j, const char *key );
#endif
