/* a5show: what a player sees of a5tream while it runs: how loud a sound is, whether it clips, and one line on the
   terminal that is written over itself. it only reads the sound. no sockets, no clocks */
#ifndef A5SHOW_H
#define A5SHOW_H
#include <stdint.h>

#define A5SHOW_LOOK 5 /* ticks that a level looks back on: 1 s */
#define A5SHOW_FULL 0x7fff0000 /* the top of a 16 bit card. 24 and 32 bit ones go a little higher */
#define A5SHOW_RUN 3 /* so many samples in a row at the top are a clip. one alone may be an honest peak */
#define A5SHOW_SILENT ( -200 ) /* dB */

typedef struct
  {
  uint32_t peak[A5SHOW_LOOK];
  int at, run[2];
  int64_t ticks, clips, last; /* ticks seen, those that clipped, and the last of these */
  } A5Level;

/* a tick of stereo sound, `frames` long. the clips may go over from one tick to the next */
void a5level_add( A5Level *l, const int32_t *pcm, int frames );

/* the peak of the last second in whole dB under full scale: 0 to -192, or A5SHOW_SILENT */
int a5level_db( const A5Level *l );

/* has it clipped in the last `ticks` ticks */
int a5level_clips( const A5Level *l, int ticks );

/* a level in words, for the line: "-18 dB", "-0 dB CLIP" for 3 s after a clip, "-18 dB (clips 2)" after that */
void a5level_words( const A5Level *l, char *t, int n );

/* use the line from now on. only for a terminal */
void a5show_on( void );
int a5show_is_on( void );

/* write the line over the last one. it is cut to the width of the terminal. nothing if it is not on */
void a5show_line( const char *t );

/* an ordinary line to stderr, which does not run into the other */
void a5show_say( const char *t );
#endif
