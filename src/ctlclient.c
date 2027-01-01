#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include "ctlclient.h"

// connect to the port that is the first word of a file; the socket, or -1
static int from_file( const char *path )
  {
  int port = 0, pid = 0;
  FILE *f = fopen( path, "r" );
  if( ! f )
    return -1;
  if( fscanf( f, "%d %d", &port, &pid ) < 1 )
    {
    fclose( f );
    return -1;
    }
  fclose( f );

  int fd = socket( AF_INET, SOCK_STREAM, 0 ), one = 1;
  struct sockaddr_in a;
  if( fd < 0 )
    return -1;
  memset( &a, 0, sizeof a );
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
  a.sin_port = htons( (unsigned short)port );

  if( connect( fd, (struct sockaddr *)&a, sizeof a ) )
    {
    close( fd );
    return -1;
    }

  setsockopt( fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one );
  return fd;
  }

// connect to the port named in DIR/ctl; the socket, or -1
int ctlc_connect( const char *dir )
  {
  char p[1200];
  snprintf( p, sizeof p, "%s/ctl", dir );
  return from_file( p );
  }

// is a file's name NAME.PID
static int is_note( const char *file, const char *name )
  {
  size_t n = strlen( name );
  if( strncmp( file, name, n ) || file[n] != '.' || ! file[n + 1] )
    return 0;
  for( const char *p = file + n + 1; *p; p++ )
    if( ! isdigit( (unsigned char)*p ) )
      return 0;
  return 1;
  }

// connect to the a5tream that runs under a name; the socket, -1 none, -2 more than one
int ctlc_connect_link( const char *name )
  {
  const char *home = getenv( "HOME" );
  char dir[1000], path[1300];
  int fd = -1;
  if( ! home || ! *name || strchr( name, '/' ) )
    return -1;

  snprintf( dir, sizeof dir, "%s/.local/state/a5tream", home );
  DIR *d = opendir( dir );
  if( ! d )
    return -1;

  // one that was killed leaves its note behind, and nothing answers there
  for( struct dirent *e; ( e = readdir( d ) ); )
    {
    if( ! is_note( e->d_name, name ) )
      continue;
    snprintf( path, sizeof path, "%s/%s", dir, e->d_name );
    int one = from_file( path );
    if( one < 0 )
      continue;
    if( fd >= 0 )
      {
      close( one );
      close( fd );
      fd = -2;
      break;
      }
    fd = one;
    }
  closedir( d );
  return fd;
  }

// one line, a byte at a time so nothing is taken past it; 1 got, 0 timeout, -1 closed
int ctlc_readline( int fd, char *buf, int n, int timeout_ms )
  {
  int len = 0;
  for( ;; )
    {
    struct pollfd p = { fd, POLLIN, 0 };
    int r = poll( &p, 1, timeout_ms );
    if( r == 0 )
      return 0;
    if( r < 0 )
      return -1;
    char ch;
    ssize_t k = recv( fd, &ch, 1, 0 );
    if( k <= 0 )
      return -1;
    if( ch == '\n' )
      {
      buf[len] = 0;
      return 1;
      }
    if( len < n - 1 )
      buf[len++] = ch;
    }
  }

// send a command and pass its reply lines to out; 0 OK, 1 ERR, -1 broken link
int ctlc_cmd( int fd, const char *line, void ( *out )( const char *, void * ), void *u )
  {
  char b[1500];
  snprintf( b, sizeof b, "%s\n", line );
  if( send( fd, b, strlen( b ), MSG_NOSIGNAL ) < 0 )
    return -1;

  for( ;; )
    {
    int r = ctlc_readline( fd, b, sizeof b, 600000 );
    if( r <= 0 )
      return -1;
    if( ! strcmp( b, "OK" ) )
      return 0;
    if( ! strncmp( b, "ERR", 3 ) )
      {
      if( out )
        out( b, u );
      return 1;
      }
    if( out )
      out( b, u );
    }
  }
