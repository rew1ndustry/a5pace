/* scribe: a thread that writes what it is given, in the order it was given, so that the loop never waits for the database. it
   knows nothing of what the items are: the store (aspstore.c) gives it a function that writes a list of them. one thread gives and
   asks; the scribe takes everything that has gathered since it last looked, and writes it in one go. */
#ifndef SCRIBE_H
#define SCRIBE_H
#include <stdint.h>

/* the start of every item, whatever follows it. the giver makes the item, the write function frees it */
typedef struct AspItem
  {
  struct AspItem *next;
  int64_t serial;
  } AspItem;

typedef struct AspScribe AspScribe;

// start the thread; write is called in it with each list of items. NULL if it cannot start
AspScribe *asp_scribe_start( void ( *write )( void *u, AspItem *list ), void *u );

// give it an item; returns at once with the item's number, counted from 1
int64_t asp_scribe_put( AspScribe *k, AspItem *it );

// the number of the last item written; never waits
int64_t asp_scribe_written( AspScribe *k );

// wait until item number serial, and so all before it, is written
void asp_scribe_wait( AspScribe *k, int64_t serial );

// write what is left, end the thread and free it
void asp_scribe_stop( AspScribe *k );
#endif
