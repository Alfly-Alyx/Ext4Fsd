/*
 * ResizeEngine.h: makes an ext2, ext3 or ext4 volume and its partition bigger
 * or smaller. Only Windows functions are used, no window is shown.
 */

#ifndef _RESIZE_ENGINE_H_
#define _RESIZE_ENGINE_H_

#include <windows.h>

#define RESIZE_ALIGN        (1024 * 1024)
#define RESIZE_TEXT         2048

typedef struct _EXT2_RESIZE {

    CHAR        Letter;

    /* the filesystem, in bytes */
    ULONGLONG   FsSize;
    ULONGLONG   FsMinimum;          /* an estimation, 0 if it is not known */
    ULONG       BlockSize;

    /* what the filesystem has at its disposal: the size of the volume */
    ULONGLONG   VolumeSize;

    /*
     * The partition. Without one, like in an unlocked LUKS volume or in a
     * volume of VeraCrypt, only the filesystem can be changed.
     */
    BOOL        HasPartition;
    ULONG       Disk;
    ULONG       Number;
    ULONGLONG   Start;
    ULONGLONG   Maximum;            /* with the free space that follows */

    /* what happened, for the user */
    CHAR        Message[RESIZE_TEXT];

    /* called with a short text when the next step begins, may be NULL */
    void      (*Step)(void *Context, const char *Text);
    void       *Context;

    /* called when a program that changes the volume was started, may be NULL */
    void      (*Started)(void *Context, DWORD Process);

} EXT2_RESIZE, *PEXT2_RESIZE;

/* Fills everything except Letter, Step, Context and Started. FALSE: see Message */
BOOL Ext2ResizeQuery(PEXT2_RESIZE Resize);

/*
 * The same without the minimum: that needs a program that opens the volume and
 * takes longer.
 */
BOOL Ext2ResizeQuerySizes(PEXT2_RESIZE Resize);

/*
 * Changes the size, after Ext2ResizeQuery. A size of 0 means as big as
 * possible. The volume can't be used meanwhile.
 *
 * The order of the steps is so that the partition is never smaller than the
 * filesystem, whenever the computer stops.
 */
BOOL Ext2ResizeRun(PEXT2_RESIZE Resize, ULONGLONG Size);

/*
 * Only the filesystem, when Windows changes the partition itself. Only Letter,
 * Step, Context and Started must be filled. A size of 0 is the size of the
 * volume. With another size the filesystem never gets bigger.
 */
BOOL Ext2ResizeOnlyFilesystem(PEXT2_RESIZE Resize, ULONGLONG Size);

#endif /* _RESIZE_ENGINE_H_ */
