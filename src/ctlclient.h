/* ctlclient: talk to a running aspace or a5tream (docs/CONTROL.md). the session dir holds "PORT PID" in ctl, and a link
   that runs by name holds the same in ~/.local/state/a5tream/NAME.PID */
#ifndef CTLCLIENT_H
#define CTLCLIENT_H

// socket, or -1
int ctlc_connect( const char *dir );

// the same for the a5tream that runs under a name. -2: more than one does
int ctlc_connect_link( const char *name );

/* send a line; call each reply line (not the final OK/ERR) through out; returns 0 for OK, 1 for ERR, -1 for a broken
   link */
int ctlc_cmd( int fd, const char *line, void ( *out )( const char *l, void *u ), void *u );

// one line; 1 got, 0 timeout, -1 closed
int ctlc_readline( int fd, char *buf, int n, int timeout_ms );

#endif
