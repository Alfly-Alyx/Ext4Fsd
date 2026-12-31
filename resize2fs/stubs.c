/* stubs.c : what main.c of resize2fs needs on Windows (study only) */
#include <windows.h>
#include <winioctl.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include "config.h"
#include "ext2_fs.h"
#include "ext2fs.h"

static int is_letter(const char *n) { return n[0] && n[1] == ':' && (!n[2] || (n[2] == '\\' && !n[3])); }

/* resize2fs only opens the file itself to know if it is a regular file */
int __real_ext2fs_open_file(const char *n, int flags, mode_t mode);
int __wrap_ext2fs_open_file(const char *n, int flags, mode_t mode)
{ return is_letter(n) ? _open("NUL", O_RDWR) : __real_ext2fs_open_file(n, flags | O_BINARY, mode); }

/* the size of the partition, not the size of the filesystem */
errcode_t __real_ext2fs_get_device_size2(const char *n, int bs, blk64_t *blocks);
errcode_t __wrap_ext2fs_get_device_size2(const char *n, int bs, blk64_t *blocks)
{
    char path[] = "\\\\.\\X:"; GET_LENGTH_INFORMATION l; DWORD b; HANDLE h; BOOL ok;
    if (!is_letter(n)) return __real_ext2fs_get_device_size2(n, bs, blocks);
    path[4] = n[0]; h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return EACCES;
    ok = DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &l, sizeof(l), &b, NULL); CloseHandle(h);
    if (!ok) return EIO;
    *blocks = l.Length.QuadPart / bs; return 0;
}
struct ext2_resize_struct;
errcode_t online_resize_fs(ext2_filsys fs, const char *m, blk64_t *n, int flags) { return EXT2_ET_UNIMPLEMENTED; }
