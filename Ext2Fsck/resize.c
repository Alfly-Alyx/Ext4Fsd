/*
 * resize.c: functions resize2fs needs that Windows does not have.
 *
 * This file may be redistributed under the terms of the GNU Public License.
 */

#include <windows.h>
#include <winioctl.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "ext2_fs.h"
#include "ext2fs.h"

/*
 * BitLocker keeps three copies of its keys at fixed places in the partition.
 * The filesystem has these blocks marked as bad, but resize2fs forgets that
 * when it moves blocks. The volume itself is decrypted, so this can only be
 * seen on the disk. Also 1 if it can't be found out.
 */
static int is_bitlocker(const char *name)
{
    static const unsigned char togo[2][16] = {
        { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
          0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 },
        { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D,
          0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 }
    };
    static unsigned char buffer[4096] __attribute__((aligned(4096)));
    VOLUME_DISK_EXTENTS extents;
    char path[64];
    HANDLE handle;
    DWORD bytes;
    BOOL ok;
    int i;

    if (name[1] == ':') {
        sprintf(path, "\\\\.\\%c:", name[0]);
        name = path;
    }
    handle = CreateFileA(name, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        return 0;       /* the error is shown when it is really opened */
    }
    ok = DeviceIoControl(handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                         &extents, sizeof(extents), &bytes, NULL);
    bytes = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!ok) {
        /* 0: a volume of another program, or in several parts */
        return bytes != ERROR_MORE_DATA && bytes != ERROR_INVALID_FUNCTION &&
               bytes != ERROR_NOT_SUPPORTED && bytes != ERROR_INVALID_PARAMETER;
    }
    if (extents.NumberOfDiskExtents != 1) {
        return 0;
    }

    sprintf(path, "\\\\.\\PhysicalDrive%lu", extents.Extents[0].DiskNumber);
    handle = CreateFileA(path, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        return 1;
    }
    ok = SetFilePointerEx(handle, extents.Extents[0].StartingOffset, NULL,
                          FILE_BEGIN) &&
         ReadFile(handle, buffer, sizeof(buffer), &bytes, NULL) &&
         bytes == sizeof(buffer);
    CloseHandle(handle);
    if (!ok || memcmp(buffer + 3, "-FVE-FS-", 8) == 0) {
        return 1;
    }
    for (i = 0; i < 2; i++) {
        if (memcmp(buffer + 160, togo[i], 16) == 0 ||
            memcmp(buffer + 424, togo[i], 16) == 0) {
            return 1;
        }
    }
    return 0;
}

/*
 * Used instead of ext2fs_open_file, see build.sh. resize2fs opens the volume
 * a second time to find out if it is an image file, whose size it changes as
 * well. Volumes can't be opened this way, and are never a file. This is done
 * before anything is read or written.
 */
int __real_ext2fs_open_file(const char *name, int flags, mode_t mode);
int __wrap_ext2fs_open_file(const char *name, int flags, mode_t mode)
{
    if (strncmp(name, "\\\\.\\", 4) == 0 ||
        (name[0] && name[1] == ':' &&
         (name[2] == 0 || (name[2] == '\\' && name[3] == 0)))) {
        if (is_bitlocker(name)) {
            fprintf(stderr, "%s uses BitLocker, its size can't be changed.\n",
                    name);
            errno = EACCES;
            return -1;
        }
        return _open("NUL", flags & O_RDWR);
    }
    return __real_ext2fs_open_file(name, flags | O_BINARY, mode);
}

/* a mounted filesystem is never resized, see volume_io.c: it is locked */
errcode_t online_resize_fs(ext2_filsys fs, const char *mtpt,
                           blk64_t *new_size, int flags)
{
    (void)fs; (void)mtpt; (void)new_size; (void)flags;
    return EXT2_ET_UNIMPLEMENTED;
}
