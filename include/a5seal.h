/* a5seal: secrets for the network. ChaCha20-Poly1305 (RFC 8439) seals and proves every message; the key comes from
   the password the players share and the name of the room (PBKDF2 with SHA-256). nothing on the way, our own meeting
   server included, can read a message or make a false one. no sockets, no clocks */
#ifndef A5SEAL_H
#define A5SEAL_H
#include <stddef.h>
#include <stdint.h>

#define A5SEAL_KEY 32
#define A5SEAL_TAG 16

/* the room's key, from its name and the shared password. slow on purpose (tens of ms) */
void a5seal_room( const char *room, const char *password, unsigned char key[A5SEAL_KEY] );

/* a key for one use, made from another key, a label, and some bytes */
void a5seal_sub( const unsigned char key[A5SEAL_KEY], const char *label, const void *data, size_t n,
                 unsigned char out[A5SEAL_KEY] );

/* bytes nobody can guess. 0 ok */
int a5seal_random( void *p, size_t n );

/* seal n bytes in place, and prove them and the readable bytes `clear`. a number may be used only once with a key */
void a5seal_lock( const unsigned char key[A5SEAL_KEY], uint64_t number, const void *clear, size_t nclear,
                  unsigned char *buf, size_t n, unsigned char tag[A5SEAL_TAG] );

/* undo a5seal_lock. 0 ok; -1 if anything was changed on the way, and then buf is left sealed */
int a5seal_open( const unsigned char key[A5SEAL_KEY], uint64_t number, const void *clear, size_t nclear,
                 unsigned char *buf, size_t n, const unsigned char tag[A5SEAL_TAG] );
#endif
