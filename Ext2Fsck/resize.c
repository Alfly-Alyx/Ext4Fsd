/*
 * resize.c: functions resize2fs needs that Windows does not have.
 *
 * This file may be redistributed under the terms of the GNU Public License.
 */

#include <fcntl.h>
#include <io.h>
#include <string.h>

#include "config.h"
#include "ext2_fs.h"
#include "ext2fs.h"

/*
 * Used instead of ext2fs_open_file, see build.sh. resize2fs opens the volume
 * a second time to find out if it is an image file, whose size it changes as
 * well. Volumes can't be opened this way, and are never a file.
 */
int __real_ext2fs_open_file(const char *name, int flags, mode_t mode);
int __wrap_ext2fs_open_file(const char *name, int flags, mode_t mode)
{
    if (strncmp(name, "\\\\.\\", 4) == 0 ||
        (name[0] && name[1] == ':' &&
         (name[2] == 0 || (name[2] == '\\' && name[3] == 0)))) {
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
