/* aspdir: folders. making one, and whether a space is running on one */
#ifndef ASPDIR_H
#define ASPDIR_H

/* make a folder and any missing ones above it. 0 when it is there afterwards, else -1 and errno */
int asp_dir_make( const char *path );
/* is a space running on this folder: its ctl file names a live process */
int asp_dir_running( const char *dir );
#endif
