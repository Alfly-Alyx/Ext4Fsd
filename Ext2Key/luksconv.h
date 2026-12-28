/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luksconv.h
 * PURPOSE:          Encrypts an ext2, ext3 or ext4 volume that already has files, where it
 *                   is (LUKS2). It can be stopped or cut at any time, and continued later
 *                   by this code or by cryptsetup.
 */

#ifndef _LUKS_CONVERT_
#define _LUKS_CONVERT_

#include "luks.h"

#define LK_STOPPED          (-5)    /* by progress, can be continued */
#define LK_IO               (-6)    /* a request failed, can be continued */
#define LK_VERIFY           (-7)    /* the disk doesn't give back what was written */
#define LK_NOT_EXT          (-8)
#define LK_NOT_CLEAN        (-9)    /* has to be mounted or checked first */
#define LK_TOO_LARGE        (-10)   /* the file system has to be made smaller first */

/* the file system must leave twice this size free at the end of the volume */
#define LK_SHIFT            (16 * 1024 * 1024)

/* all functions return 0 on success. Offsets and sizes are multiples of sector */
struct lk_disk {
    int               (*read)(void *context, unsigned long long offset, void *data, size_t size);
    int               (*write)(void *context, unsigned long long offset, const void *data,
                               size_t size);
    int               (*flush)(void *context);          /* up to the disk itself */
    int               (*random)(void *context, void *data, size_t size);
    /* not 0 to stop, may be NULL */
    int               (*progress)(void *context, unsigned long long done,
                                  unsigned long long total);
    void               *context;
    unsigned long long  size;           /* of the volume, in bytes */
    unsigned int        sector;         /* the smallest write, 512 to 4096 */
};

struct lk_kdf {
    unsigned int        time, memory, lanes;    /* of argon2id, memory in KB */
};

enum { LK_CONVERT_NONE,         /* not encrypted by this code */
       LK_CONVERT_BEGUN,        /* to be continued with lk_convert */
       LK_CONVERT_DONE };       /* a LUKS volume */

/* what is on the volume, nothing is written */
int lk_convert_state(const struct lk_disk *disk, unsigned int shift, int *state);

/* encrypts the volume, that nothing else may use: starts, or continues what was begun.
   The passphrase must then be the one of the start */
int lk_convert(const struct lk_disk *disk, unsigned int shift, const struct lk_kdf *kdf,
               const char *pass, size_t pass_size);

#endif /* _LUKS_CONVERT_ */
