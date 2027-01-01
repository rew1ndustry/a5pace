/* a5control DIR COMMAND...   send one command to a running aspace and print the reply
   a5control NAME COMMAND...  the same to the a5tream that runs under NAME: HELP lists its commands. no command: STATUS
   a5control DIR WATCH         print events as they happen: "@tick type json"
   a5control DIR              the one line status
   commands: STATE LINE TAKES SAFE LIVE SYNC RELEARN GATE n|+n|-n RING n AUTOMIX off|fade n|overlap n|swap [each]
             REVERT seq (while SAFE) EDGE drop|starve frames QUIT; with a simulated card: SIM BURST ch amp [ticks],
             SIM DUP 0|1, STEP n (waits until done) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ctlclient.h"

// print one line of a reply
static void show( const char *l, void *u )
  {
  (void)u;
  puts( l );
  }

// connect (starting the space first if asked), send the command, and print what comes back
int main( int argc, char **argv )
  {
  int start =
      argc > 1 &&
      ! strcmp( argv[1], "--start" ); /* a5control --start DIR CMD...: start the space first if it is not running */
  if( start )
    {
    argv++;
    argc--;
    }

  if( argc < 2 )
    {
    fprintf( stderr, "usage: a5control [--start] DIR [COMMAND...]     a space\n"
                     "       a5control NAME [COMMAND...]              a link started with a5tream NAME\n" );
    return 2;
    }

  int fd = ctlc_connect( argv[1] );
  if( fd < 0 && start )
    {
    char l[1300];
    snprintf( l, sizeof l, "a5start '%s' >&2", argv[1] );
    if( system( l ) == 0 )
      fd = ctlc_connect( argv[1] );
    }

  // not a space that runs: a link of that name
  const char *usual = "LINE";
  if( fd < 0 && ! start )
    {
    fd = ctlc_connect_link( argv[1] );
    usual = "STATUS";
    }
  if( fd == -2 )
    {
    fprintf( stderr, "a5control: more than one a5tream runs as %s\n", argv[1] );
    return 1;
    }
  if( fd < 0 )
    {
    fprintf( stderr, "a5control: %s is not running (no control port)\n", argv[1] );
    return 1;
    }

  char line[1000];
  snprintf( line, sizeof line, "%s", usual );
  if( argc > 2 )
    {
    line[0] = 0;
    for( int i = 2; i < argc; i++ )
      {
      if( i > 2 )
        strcat( line, " " );
      strncat( line, argv[i], sizeof line - strlen( line ) - 2 );
      }
    }

  int rc = ctlc_cmd( fd, line, show, NULL );
  if( rc == 0 && ! strcasecmp( line, "WATCH" ) )
    {
    char b[1200];
    int r;
    fflush( stdout );
    while( ( r = ctlc_readline( fd, b, sizeof b, -1 ) ) > 0 )
      {
      puts( b );
      fflush( stdout );
      }
    }

  close( fd );
  return rc < 0 ? 1 : rc;
  }
