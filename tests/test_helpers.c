/* the small helpers that every program shares: reading our JSON (aspjson.h) and the folder of a space (aspdir.h) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "aspdir.h"
#include "aspjson.h"

static int bad;
#define CHECK( c )                                                                                                     \
  do                                                                                                                   \
    {                                                                                                                  \
    if( ! ( c ) )                                                                                                      \
      {                                                                                                                \
      printf( "FAIL line %d: %s\n", __LINE__, #c );                                                                    \
      bad++;                                                                                                           \
      }                                                                                                                \
    } while( 0 )

/* numbers: plain, in quotes, missing, and not a number at all */
static void test_numbers( void )
  {
  const char *j = "{\"take\":12,\"gsh\":-3,\"loop\":123456789012,\"old\":\"7\",\"spaced\": 5,\"peak\":null,"
                  "\"len\":2.75,\"last\":9}";
  CHECK( asp_json_int( j, "take", 0 ) == 12 );
  CHECK( asp_json_int( j, "gsh", 0 ) == -3 );
  CHECK( asp_json_int( j, "loop", 0 ) == 123456789012LL );
  CHECK( asp_json_int( j, "old", 0 ) == 7 );
  CHECK( asp_json_int( j, "spaced", 0 ) == 5 );
  CHECK( asp_json_int( j, "peak", -1 ) == -1 );
  CHECK( asp_json_int( j, "none", 42 ) == 42 );
  CHECK( asp_json_int( j, "ast", 42 ) == 42 ); /* the end of another key is not the key */
  CHECK( asp_json_int( j, "last", 0 ) == 9 );
  CHECK( asp_json_int( "", "take", 1 ) == 1 );

  CHECK( asp_json_real( j, "len", 0 ) == 2.75 );
  CHECK( asp_json_real( j, "gsh", 0 ) == -3 );
  CHECK( asp_json_real( j, "none", 1.5 ) == 1.5 );
  }

/* strings: copied, cut to fit, and left alone when missing */
static void test_strings( void )
  {
  const char *j = "{\"why\":\"overlap\",\"empty\":\"\",\"peak_db\":[-12.5,-3.0],\"n\":1}";
  char out[20] = "before", small[4];

  CHECK( asp_json_str( j, "none", out, sizeof out ) == 0 && ! strcmp( out, "before" ) );
  CHECK( asp_json_str( j, "n", out, sizeof out ) == 0 && ! strcmp( out, "before" ) );
  CHECK( asp_json_str( j, "why", out, sizeof out ) == 1 && ! strcmp( out, "overlap" ) );
  CHECK( asp_json_str( j, "empty", out, sizeof out ) == 1 && ! out[0] );
  CHECK( asp_json_str( j, "why", small, sizeof small ) == 1 && ! strcmp( small, "ove" ) );

  CHECK( asp_json_is( j, "why", "overlap" ) );
  CHECK( ! asp_json_is( j, "why", "over" ) );
  CHECK( ! asp_json_is( j, "why", "overlaps" ) );
  CHECK( ! asp_json_is( j, "none", "" ) );

  CHECK( asp_json_louder( j, "peak_db" ) == -3.0 );
  CHECK( asp_json_louder( "{\"peak_db\":[-3.0,-12.5]}", "peak_db" ) == -3.0 );
  CHECK( asp_json_louder( j, "none" ) == 0 );
  }

/* folders: made with their parents, and whether a space runs there */
static void test_folders( void )
  {
  char top[] = "/tmp/a5helpers_XXXXXX", p[200], cmd[250];
  struct stat sb;
  FILE *f;
  if( ! mkdtemp( top ) )
    {
    CHECK( ! "a folder to test in" );
    return;
    }

  snprintf( p, sizeof p, "%s/one/two/three", top );
  CHECK( asp_dir_make( p ) == 0 && ! stat( p, &sb ) && S_ISDIR( sb.st_mode ) );
  CHECK( asp_dir_make( p ) == 0 ); /* there already */

  CHECK( ! asp_dir_running( top ) ); /* no ctl file */
  snprintf( p, sizeof p, "%s/ctl", top );
  f = fopen( p, "w" );
  fprintf( f, "4000 %d\n", (int)getpid() );
  fclose( f );
  CHECK( asp_dir_running( top ) );
  f = fopen( p, "w" );
  fprintf( f, "4000\n" );
  fclose( f );
  CHECK( ! asp_dir_running( top ) ); /* no process named */

  snprintf( p, sizeof p, "%s/ctl/below", top );
  CHECK( asp_dir_make( p ) == -1 ); /* a file is in the way */

  snprintf( cmd, sizeof cmd, "rm -rf '%s'", top );
  CHECK( system( cmd ) == 0 );
  }

/* run them all */
int main( void )
  {
  test_numbers();
  test_strings();
  test_folders();
  printf( bad ? "test_helpers: %d FAILED\n" : "test_helpers: ok\n", bad );
  return bad != 0;
  }
