/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luksdisk.h
 * PURPOSE:          Direct access to a volume of Windows, for luksconv.c.
 */

#ifndef _LUKS_DISK_
#define _LUKS_DISK_

#include <windows.h>
#include "luksconv.h"

struct lk_volume_disk {
    struct lk_disk  disk;           /* progress and its context are for the caller */
    HANDLE          handle;
    PUCHAR          buffer;
    BOOL            locked;
    DWORD           error;          /* of the last request that failed */
};

/* Path: \\.\X: or \\?\GLOBALROOT\Device\HarddiskVolumeN. With Write, the volume is locked
   and dismounted: nothing else can use it until lk_close_disk. Returns an error of Windows,
   ERROR_ACCESS_DENIED if files are open, ERROR_NOT_SUPPORTED if BitLocker is on, also when
   it is unlocked. Without Write first, before the file system is made smaller */
DWORD lk_open_disk(struct lk_volume_disk *d, PCWSTR Path, BOOL Write);
void lk_close_disk(struct lk_volume_disk *d);

#endif /* _LUKS_DISK_ */
