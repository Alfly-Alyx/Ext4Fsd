/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             lvm.h
 * PURPOSE:          Logical volumes of Linux (LVM2) of a disk, from their description
 *                   on that disk. Only the ones whose data is there, as it is.
 */

#ifndef _LVM_HEADER_
#define _LVM_HEADER_

#include <stddef.h>

#define LV_OK               0
#define LV_INVALID          (-1)    /* not LVM2, or damaged */
#define LV_MEMORY           (-3)

#define LV_ID_SIZE          32
#define LV_MAX_VOLUMES      64
#define LV_MAX_SEGMENTS     1024    /* of all volumes */
#define LV_MAX_TEXT         (4 * 1024 * 1024)

struct lv_segment {
    unsigned long long  offset, size;       /* in the disk, in bytes */
};

struct lv_volume {
    char                name[128];
    char                id[LV_ID_SIZE + 1];
    unsigned long long  size;
    unsigned int        first, count;       /* in lv_group.segment */
    int                 read_only;          /* asked, or other volumes need its data as is */
};

struct lv_group {
    char                name[128];
    unsigned int        volumes, segments;
    unsigned int        skipped;            /* on several disks, thin volumes, mirrors... */
    int                 hibernated;         /* Linux is, and still has these volumes open */
    struct lv_volume    volume[LV_MAX_VOLUMES];
    struct lv_segment   segment[LV_MAX_SEGMENTS];
};

/* bytes of the disk, returns 0 on success */
typedef int (*lv_read)(void *context, unsigned long long offset, void *data, size_t size);

int lv_open(lv_read read, void *context, struct lv_group *group);

#endif /* _LVM_HEADER_ */
