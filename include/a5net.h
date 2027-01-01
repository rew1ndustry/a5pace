/* a5net: what every kind of a5tream shares: the options, the sealed packets, hellos, and the ways to the others
   (a5meet, STUN). the packets are described at the top of a5tream.c and a5both.c */
#ifndef A5NET_H
#define A5NET_H
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <netinet/in.h>
#include <time.h>
#include "a5meet.h"
#include "a5seal.h"
#include "a5show.h"
#include "a5tick.h"
#include "ctlsrv.h"

#define TICK_BYTES ( ASP_TICK * 2 * 4 )
#define TICK_MS 200
#define HEAD 20
#define PACKET 1400
#define KNOWN 64

enum
  {
  HELLO = 1,
  REPORT,
  DATA,
  BYE,
  KEEP,
  RUNS, /* the rest are for both ways at once: see a5both.c */
  WANT,
  DONE,
  SOUND = 32, /* these and DATA may come in any order */
  FILL,
  LOW
  };

typedef struct
  {
  int port, ctl, max, start, depth, buffer, most, card, verbose, quiet, far, from; /* quiet: no figures, no line */
  int idle, until_full; /* for both: bits of a quiet input, and stop when all is filled in */
  int finish; /* for both: send nothing, and stop when both stores have everything, whatever the other's input does */
  char role; /* 's' sends, 'h' hears, 'b' both */
  int64_t seconds;
  char room[100], secret[200], meet[400], stun[200], peer[200], name[32], map[400], store[400], ctl_file[400];
  } Options;

/* what both sides have */
typedef struct
  {
  int fd, port, far;
  unsigned char id[8], room_key[A5SEAL_KEY], key[A5SEAL_KEY];
  uint64_t number;
  A5Meet *meet;
  struct sockaddr_in peer, stun;
  unsigned char stun_id[12];
  int64_t stun_at, meet_at, hello_at;
  A5MeetPeer other[A5MEET_PEERS];
  int others;

  struct
    {
    unsigned char id[8], key[A5SEAL_KEY];
    uint64_t number;
    int used;
    } known[KNOWN];

  int known_at;
  CtlSrv *ctl;
  } Net;

/* a signal came, or QUIT */
extern volatile sig_atomic_t stopped;

/* ms since some moment */
int64_t now_ms( void );

/* a line to the player */
void say( const char *form, ... );

/* a player's input has clipped: said at once, and then once a minute at most. nothing if the line says it, or if quiet */
void say_clip( const Options *o, const A5Level *l, int64_t now );

/* how long the program has run, for the line: h:mm:ss */
void time_words( char *t, size_t n );

/* a fault that ends the program */
void die( const char *why );

/* wait until a moment, given in ns from a start. a signal ends the wait */
void until( const struct timespec *from, int64_t ns );

/* all of it to stdout, however many writes it takes. 0 ok */
int write_all( const unsigned char *b, size_t n );

/* open the socket, make the keys, and find out who is about */
void net_open( Net *net, Options *o );

/* now and then: the STUN question, and what the meeting page knows */
void net_care( Net *net, int64_t now );

/* seal and send a body of n bytes. it begins at packet + HEAD, and the proof goes behind it */
void net_put( Net *net, const struct sockaddr_in *to, unsigned char *packet, size_t n );

/* one good packet: its body is at p + HEAD. returns the body's length, 0 for nothing of use, -1 when there are no
   more */
int net_take( Net *net, unsigned char *p, size_t most, struct sockaddr_in *from );

/* "I am here" */
void net_hello( Net *net, const struct sockaddr_in *to, char role, const unsigned char *whom );

/* send and hear at once (a5both.c) */
int run_both( Options *o );
#endif
