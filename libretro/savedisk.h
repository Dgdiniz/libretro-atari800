#ifndef SAVEDISK_H
#define SAVEDISK_H

#include <stdbool.h>

/* What a game writes on its disks, kept in the save directory while the files
 * the player gave are never written (see savedisk.c). */

/* Where the changes are kept, and where the drives have their copies
 * meanwhile. */
void savedisk_set_directories(const char *save_directory, const char *work_directory);

/* Whether what is written on this disk goes to a copy of it. Two disks of the
 * same bytes are told apart by the order they are first asked about in. */
bool savedisk_covers(const char *disk);

/* Whether what was kept of this disk does not open: the drive is to say the
 * disk is write-protected. */
bool savedisk_is_damaged(const char *disk);

/* The copy a drive opens in place of this disk; NULL when no game has written
 * on it. */
const char *savedisk_copy(const char *disk);

/* The same, made now when there is none: for a drive's first write. NULL when
 * it cannot be. */
const char *savedisk_make_copy(const char *disk);

/* Makes the copies of the disks earlier sessions wrote on. For the machine's
 * first frame: a frontend may lay the saves down once the game is loaded. A
 * disk met after it gets its own at once. */
void savedisk_bring_back(void);

/* A drive wrote on this disk's copy, and the file has it. */
void savedisk_written(const char *disk);

/* Once a frame: whether it is time to keep what was written. */
bool savedisk_due(void);

/* Keeps what was written since the last time. */
bool savedisk_store(void);

/* The same, and forgets every disk. No drive may have a copy open. */
void savedisk_reset(void);

#endif /* SAVEDISK_H */
