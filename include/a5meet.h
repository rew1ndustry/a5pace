/* a5meet: how two a5tream programs find each other. a thread of its own posts where we may be reached to the meeting
   page (cloud/a5meet.php), sealed, and collects the same from the others. only this hand-off touches the web server;
   sound goes straight from one program to the other. posix sockets, IPv4 */
#ifndef A5MEET_H
#define A5MEET_H
#include <stdint.h>
#include <netinet/in.h>
#include "a5seal.h"

#define A5MEET_ADDRS 16
#define A5MEET_PEERS 32

typedef struct
  {
  char id[17], role; /* 's' sends, 'h' hears */
  char name[32];
  int n;
  struct sockaddr_in at[A5MEET_ADDRS];
  } A5MeetPeer;

typedef struct A5Meet A5Meet;

/* start the thread. url: http://host[:port]/path. port: our UDP port, in host order */
A5Meet *a5meet_open( const char *url, const unsigned char key[A5SEAL_KEY], const char *id, char role, const char *name,
                     int port );

/* ask every `every` ms from now on; 0: not at all */
void a5meet_every( A5Meet *m, int every );

/* an address of ours that someone else saw (from a STUN reply) */
void a5meet_seen( A5Meet *m, const struct sockaddr_in *at );

/* the others, as last heard. returns how many */
int a5meet_peers( A5Meet *m, A5MeetPeer *p, int most );

/* a line about how it goes, for the status */
void a5meet_state( A5Meet *m, char *text, size_t n );

/* say goodbye to the page and stop. waits for a request under way, 5 s at most */
void a5meet_close( A5Meet *m );

/* look a name up: "host:port". 0 ok */
int a5meet_find( const char *hostport, struct sockaddr_in *at );
#endif
