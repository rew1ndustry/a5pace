#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include "aspdir.h"

// make a folder and any missing ones above it
int asp_dir_make( const char *path )
  {
  char b[1300];
  snprintf( b, sizeof b, "%s", path );

  for( char *p = b + 1; *p; p++ )
    if( *p == '/' )
      {
      *p = 0;
      mkdir( b, 0777 );
      *p = '/';
      }

  return mkdir( b, 0777 ) == 0 || errno == EEXIST ? 0 : -1;
  }

// is a space running on this folder: its ctl file names a live process
int asp_dir_running( const char *dir )
  {
  char p[1200];
  int port, pid;
  snprintf( p, sizeof p, "%s/ctl", dir );
  FILE *f = fopen( p, "r" );
  if( ! f )
    return 0;

  int ok = fscanf( f, "%d %d", &port, &pid ) == 2;
  fclose( f );
  return ok && kill( pid, 0 ) == 0;
  }
