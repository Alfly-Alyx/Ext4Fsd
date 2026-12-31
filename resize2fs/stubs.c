/* stubs.c : what main.c of resize2fs needs on Windows (study only) */
#include <windows.h>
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

struct ext2_resize_struct;
errcode_t online_resize_fs(ext2_filsys fs, const char *m, blk64_t *n, int flags) { return EXT2_ET_UNIMPLEMENTED; }
