/*
 * remap.c: lets resize2fs change the extents of a file in one step.
 *
 * resize2fs changes the blocks of a file one after the other, and for each of
 * them it writes the inode and the blocks of the extent tree again. If the
 * power fails then, the extents overlap, and e2fsck has to cut off the file.
 *
 * Here the new extent tree is written to unused blocks. The old one is still
 * complete until the inode is written, and that is one write in one sector.
 * So after a power failure the file has either its old or its new blocks, and
 * both have the same data.
 *
 * build.sh makes resize2fs.c use these functions in place of the functions of
 * libext2fs with nearly the same names.
 *
 * This file may be redistributed under the terms of the GNU Public License.
 */

#include "config.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "ext2_fs.h"
#include "ext2fs.h"
#include "ext3_extents.h"
#include "resize2fs.h"

typedef int (*block_func)(ext2_filsys fs, blk64_t *block, e2_blkcnt_t count,
                          blk64_t ref_block, int ref_offset, void *data);

struct map {
    blk64_t     lblk;
    blk64_t     pblk;
    unsigned    len;
    int         uninit;
};

struct blocks {
    blk64_t    *list;
    size_t      count, size;
};

struct tree {
    struct map *map;
    size_t      count, size;
    struct blocks nodes;        /* the blocks of the extent tree */
    int         bad_csum;       /* the checksums are for another inode */
};

/* old extent trees, they are kept until the changed inodes are on the disk */
static struct blocks unused;
static ext2_filsys old_fs, new_fs;

static errcode_t add_block(struct blocks *b, blk64_t block)
{
    void *p;

    if (b->count == b->size) {
        p = realloc(b->list, (b->size * 2 + 64) * sizeof(blk64_t));
        if (p == NULL) {
            return EXT2_ET_NO_MEMORY;
        }
        b->list = p;
        b->size = b->size * 2 + 64;
    }
    b->list[b->count++] = block;
    return 0;
}

static errcode_t add_map(struct tree *t, blk64_t lblk, blk64_t pblk,
                         unsigned len, int uninit)
{
    unsigned max = uninit ? EXT_UNINIT_MAX_LEN : EXT_INIT_MAX_LEN;
    struct map *m = t->count ? &t->map[t->count - 1] : NULL;
    void *p;

    if (m && m->uninit == uninit && m->lblk + m->len == lblk &&
        m->pblk + m->len == pblk && m->len + len <= max) {
        m->len += len;
        return 0;
    }
    if (t->count == t->size) {
        p = realloc(t->map, (t->size * 2 + 64) * sizeof(struct map));
        if (p == NULL) {
            return EXT2_ET_NO_MEMORY;
        }
        t->map = p;
        t->size = t->size * 2 + 64;
    }
    m = &t->map[t->count++];
    m->lblk = lblk;
    m->pblk = pblk;
    m->len = len;
    m->uninit = uninit;
    return 0;
}

static void free_tree(struct tree *t)
{
    free(t->map);
    free(t->nodes.list);
    memset(t, 0, sizeof(*t));
}

/* reads the extents in one block of the tree and below it */
static errcode_t read_node(ext2_filsys fs, ext2_ino_t ino, struct tree *t,
                           struct ext3_extent_header *eh, int size, int depth)
{
    struct ext3_extent *ex = (struct ext3_extent *)(eh + 1);
    struct ext3_extent_idx *ix = (struct ext3_extent_idx *)(eh + 1);
    struct map *last;
    errcode_t rc;
    blk64_t block;
    unsigned len;
    char *buf;
    int i, uninit;

    rc = ext2fs_extent_header_verify(eh, size);
    if (rc) {
        return rc;
    }
    if (ext2fs_le16_to_cpu(eh->eh_depth) != depth || depth > 5) {
        return EXT2_ET_EXTENT_HEADER_BAD;
    }

    for (i = 0; depth == 0 && i < ext2fs_le16_to_cpu(eh->eh_entries); i++) {
        len = ext2fs_le16_to_cpu(ex[i].ee_len);
        uninit = len > EXT_INIT_MAX_LEN;
        if (uninit) {
            len -= EXT_INIT_MAX_LEN;
        }
        last = t->count ? &t->map[t->count - 1] : NULL;
        if (len == 0 || (last && ext2fs_le32_to_cpu(ex[i].ee_block) <
                                 last->lblk + last->len)) {
            return EXT2_ET_EXTENT_INVALID_LENGTH;
        }
        rc = add_map(t, ext2fs_le32_to_cpu(ex[i].ee_block),
                     ext2fs_le32_to_cpu(ex[i].ee_start) +
                     ((blk64_t)ext2fs_le16_to_cpu(ex[i].ee_start_hi) << 32),
                     len, uninit);
        if (rc) {
            return rc;
        }
    }
    if (depth == 0) {
        return 0;
    }

    buf = malloc(fs->blocksize);
    if (buf == NULL) {
        return EXT2_ET_NO_MEMORY;
    }
    for (i = 0; i < ext2fs_le16_to_cpu(eh->eh_entries) && rc == 0; i++) {
        block = ext2fs_le32_to_cpu(ix[i].ei_leaf) +
                ((blk64_t)ext2fs_le16_to_cpu(ix[i].ei_leaf_hi) << 32);
        if (block < fs->super->s_first_data_block ||
            block >= ext2fs_blocks_count(fs->super)) {
            rc = EXT2_ET_BAD_BLOCK_NUM;
            break;
        }
        rc = io_channel_read_blk64(fs->io, block, 1, buf);
        if (rc == 0) {
            rc = add_block(&t->nodes, block);
        }
        if (rc == 0) {
            rc = ext2fs_extent_header_verify(buf, fs->blocksize);
        }
        if (rc == 0) {
            if (!ext2fs_extent_block_csum_verify(fs, ino, (void *)buf)) {
                t->bad_csum = 1;
            }
            rc = read_node(fs, ino, t, (void *)buf, fs->blocksize, depth - 1);
        }
    }
    free(buf);
    return rc;
}

/* an unused block for the new tree */
static errcode_t new_node(ext2_filsys fs, struct blocks *spare, blk64_t *block)
{
    errcode_t rc;

    if (spare->count) {
        *block = spare->list[--spare->count];
        return 0;
    }
    rc = fs->get_alloc_block(fs, 0, block);
    if (rc && unused.count) {
        /* the disk is full, so use the oldest block that was given up */
        rc = io_channel_flush(fs->io);
        *block = unused.list[0];
        memmove(unused.list, unused.list + 1,
                --unused.count * sizeof(blk64_t));
    }
    return rc;
}

/* writes the new tree, and the inode last */
static errcode_t write_tree(ext2_filsys fs, ext2_ino_t ino,
                            struct ext2_inode *inode, struct tree *t,
                            size_t old_nodes, struct blocks *spare)
{
    int per_block = (fs->blocksize - sizeof(struct ext3_extent_header)) /
                    sizeof(struct ext3_extent);
    int per_inode = (sizeof(inode->i_block) -
                     sizeof(struct ext3_extent_header)) /
                    sizeof(struct ext3_extent);
    blk64_t end = (EXT2_I_SIZE(inode) + fs->blocksize - 1) / fs->blocksize;
    size_t i, j, k, n, count = t->count, nodes = 0;
    struct ext3_extent_header *eh;
    struct ext3_extent_idx *ix;
    struct ext3_extent *ex;
    struct map *level = t->map; /* the level above is made in the same array */
    blk64_t block;
    errcode_t rc = 0;
    int depth, root;
    char *buf;

    buf = malloc(fs->blocksize);
    if (buf == NULL) {
        return EXT2_ET_NO_MEMORY;
    }
    for (depth = 0;; depth++) {
        root = count <= (size_t)per_inode;
        for (i = j = 0; i < count || root; i += n, j++) {
            n = count - i;
            if (n > (size_t)per_block) {
                n = per_block;
                /* e2fsck repairs trees where a block starts behind the end
                   of the file, so the last ones of such extents, that were
                   only allocated, stay together with one of the file */
                if (level[i + n].lblk >= end) {
                    for (k = n - 1; k > 0 && level[i + k].lblk >= end; k--) {
                    }
                    n = k ? k : n;
                }
            }
            memset(buf, 0, fs->blocksize);
            eh = (struct ext3_extent_header *)buf;
            eh->eh_magic = ext2fs_cpu_to_le16(EXT3_EXT_MAGIC);
            eh->eh_entries = ext2fs_cpu_to_le16(n);
            eh->eh_max = ext2fs_cpu_to_le16(root ? per_inode : per_block);
            eh->eh_depth = ext2fs_cpu_to_le16(depth);
            ex = (struct ext3_extent *)(eh + 1);
            ix = (struct ext3_extent_idx *)(eh + 1);
            for (k = 0; k < n; k++) {
                struct map *m = &level[i + k];

                if (depth == 0) {
                    ex[k].ee_block = ext2fs_cpu_to_le32(m->lblk);
                    ex[k].ee_len = ext2fs_cpu_to_le16(m->len +
                                       (m->uninit ? EXT_INIT_MAX_LEN : 0));
                    ex[k].ee_start = ext2fs_cpu_to_le32(m->pblk & 0xffffffff);
                    ex[k].ee_start_hi = ext2fs_cpu_to_le16(m->pblk >> 32);
                } else {
                    ix[k].ei_block = ext2fs_cpu_to_le32(m->lblk);
                    ix[k].ei_leaf = ext2fs_cpu_to_le32(m->pblk & 0xffffffff);
                    ix[k].ei_leaf_hi = ext2fs_cpu_to_le16(m->pblk >> 32);
                }
            }
            if (root) {
                memcpy(inode->i_block, buf, sizeof(inode->i_block));
                break;
            }
            rc = new_node(fs, spare, &block);
            if (rc == 0) {
                rc = ext2fs_extent_block_csum_set(fs, ino, eh);
            }
            if (rc == 0) {
                rc = io_channel_write_blk64(fs->io, block, 1, buf);
            }
            if (rc) {
                goto out;
            }
            nodes++;
            level[j].lblk = level[i].lblk;
            level[j].pblk = block;
        }
        if (root) {
            break;
        }
        count = j;
    }

    if (nodes > old_nodes) {
        ext2fs_iblk_add_blocks(fs, inode, nodes - old_nodes);
    } else if (nodes < old_nodes) {
        ext2fs_iblk_sub_blocks(fs, inode, old_nodes - nodes);
    }
    if (nodes) {
        rc = io_channel_flush(fs->io);
    }
    if (rc == 0) {
        rc = ext2fs_write_inode(fs, ino, inode);
    }
out:
    free(buf);
    return rc;
}

/*
 * Space behind the end of the file that was only allocated can be in many
 * pieces after it was moved. Too many for one block of the tree: e2fsck would
 * take that for an error, see write_tree. There is no data in it, so the last
 * pieces are given up.
 */
static errcode_t cut_allocated(ext2_filsys fs, struct ext2_inode *inode,
                               struct tree *t)
{
    blk64_t end = (EXT2_I_SIZE(inode) + fs->blocksize - 1) / fs->blocksize;
    size_t max = (fs->blocksize - sizeof(struct ext3_extent_header)) /
                 sizeof(struct ext3_extent) - 1;
    size_t first = t->count;
    struct map *m;
    errcode_t rc = 0;
    unsigned j;

    while (first > 0 && t->map[first - 1].lblk >= end &&
           t->map[first - 1].uninit) {
        first--;
    }
    while (t->count - first > max && rc == 0) {
        m = &t->map[--t->count];
        for (j = 0; j < m->len && rc == 0; j++) {
            rc = add_block(&unused, m->pblk + j);
        }
        ext2fs_iblk_sub_blocks(fs, inode, m->len);
    }
    return rc;
}

static void set_filesystems(ext2_filsys fs)
{
    ext2_resize_t rfs = fs->priv_data;

    if (rfs) {
        old_fs = rfs->old_fs;
        new_fs = rfs->new_fs;
    }
}

static errcode_t load(ext2_filsys fs, ext2_ino_t ino, struct ext2_inode *inode,
                      struct tree *t)
{
    memset(t, 0, sizeof(*t));
    if (!(inode->i_flags & EXT4_EXTENTS_FL) ||
        (inode->i_flags & EXT4_INLINE_DATA_FL) ||
        EXT2FS_CLUSTER_RATIO(fs) != 1 || fs->get_alloc_block == NULL) {
        return EXT2_ET_INODE_NOT_EXTENT;
    }
    return read_node(fs, ino, t, (void *)inode->i_block,
                     sizeof(inode->i_block),
                     ext2fs_le16_to_cpu(((struct ext3_extent_header *)
                                         inode->i_block)->eh_depth));
}

/* in place of ext2fs_block_iterate3 */
errcode_t remap_block_iterate(ext2_filsys fs, ext2_ino_t ino, int flags,
                              char *buf, block_func func, void *data)
{
    struct tree old, new;
    struct blocks spare;
    struct ext2_inode inode;
    blk64_t block;
    errcode_t rc;
    size_t i;
    unsigned j;
    int ret = 0;

    set_filesystems(fs);
    rc = ext2fs_read_inode(fs, ino, &inode);
    if (rc) {
        return rc;
    }
    rc = load(fs, ino, &inode, &old);
    if (rc || flags) {
        free_tree(&old);
        return ext2fs_block_iterate3(fs, ino, flags, buf, func, data);
    }

    memset(&new, 0, sizeof(new));
    memset(&spare, 0, sizeof(spare));
    for (i = 0; i < old.nodes.count && rc == 0; i++) {
        block = old.nodes.list[i];
        ret |= func(fs, &block, -1, 0, 0, data);
        /* a block that was moved has a copy, and nothing uses it yet */
        if (block != old.nodes.list[i]) {
            rc = add_block(&spare, block);
        } else {
            rc = add_block(&new.nodes, block);
        }
        if (ret & BLOCK_ABORT) {
            goto out;
        }
    }
    for (i = 0; i < old.count; i++) {
        for (j = 0; j < old.map[i].len && rc == 0; j++) {
            block = old.map[i].pblk + j;
            ret |= func(fs, &block, old.map[i].lblk + j, 0, 0, data);
            rc = add_map(&new, old.map[i].lblk + j, block, 1,
                         old.map[i].uninit);
            if (ret & BLOCK_ABORT) {
                goto out;
            }
        }
    }
    if (rc == 0 && ((ret & BLOCK_CHANGED) || old.bad_csum)) {
        for (i = 0; i < new.nodes.count && rc == 0; i++) {
            rc = add_block(&unused, new.nodes.list[i]);
        }
        if (rc == 0) {
            rc = cut_allocated(fs, &inode, &new);
        }
        if (rc == 0) {
            rc = write_tree(fs, ino, &inode, &new, old.nodes.count, &spare);
        }
        for (i = 0; i < spare.count && rc == 0; i++) {
            rc = add_block(&unused, spare.list[i]);
        }
    }
out:
    free_tree(&old);
    free_tree(&new);
    free(spare.list);
    return rc;
}

/*
 * In place of ext2fs_fix_extents_checksums. The checksums contain the number
 * of the inode. The tree of an inode with a new number is still used by the
 * inode with the old number, as long as the directories have the old one.
 */
errcode_t remap_fix_checksums(ext2_filsys fs, ext2_ino_t ino,
                              struct ext2_inode *unchanged)
{
    struct ext2_inode inode;
    struct blocks spare;
    struct tree t;
    errcode_t rc;
    size_t i;

    set_filesystems(fs);
    rc = ext2fs_read_inode(fs, ino, &inode);
    if (rc) {
        return rc;
    }
    rc = load(fs, ino, &inode, &t);
    if (rc) {
        free_tree(&t);
        return ext2fs_fix_extents_checksums(fs, ino, unchanged);
    }
    memset(&spare, 0, sizeof(spare));
    if (t.bad_csum) {
        for (i = 0; i < t.nodes.count && rc == 0; i++) {
            rc = add_block(&unused, t.nodes.list[i]);
        }
        if (rc == 0) {
            rc = write_tree(fs, ino, &inode, &t, t.nodes.count, &spare);
        }
    }
    free_tree(&t);
    return rc;
}

/*
 * The inodes that were moved are in a part of the inode tables that was not
 * used before, and e2fsck doesn't look there. If the power fails when some of
 * the directories have the new numbers, it finds these inodes too late, when
 * it has already used their blocks for other files. So the group descriptors
 * have to be on the disk before the directories are changed.
 */
static void write_groups(void)
{
    int changed = 0;
    dgrp_t i;

    if (!ext2fs_has_group_desc_csum(old_fs)) {
        return;
    }
    for (i = 0; i < old_fs->group_desc_count &&
                i < new_fs->group_desc_count; i++) {
        if (ext2fs_bg_itable_unused(new_fs, i) <
            ext2fs_bg_itable_unused(old_fs, i)) {
            ext2fs_bg_itable_unused_set(old_fs, i,
                                        ext2fs_bg_itable_unused(new_fs, i));
        } else if (!ext2fs_bg_flags_test(old_fs, i, EXT2_BG_INODE_UNINIT) ||
                   ext2fs_bg_flags_test(new_fs, i, EXT2_BG_INODE_UNINIT)) {
            continue;
        }
        ext2fs_bg_flags_clear(old_fs, i, EXT2_BG_INODE_UNINIT);
        ext2fs_group_desc_csum_set(old_fs, i);
        changed = 1;
    }
    if (changed) {
        ext2fs_mark_super_dirty(old_fs);
        ext2fs_flush(old_fs);
    }
}

/* in place of ext2fs_close_inode_scan, all inodes are changed then */
void remap_close_scan(ext2_inode_scan scan)
{
    size_t i;

    for (i = 0; i < unused.count; i++) {
        if (unused.list[i] < ext2fs_blocks_count(new_fs->super)) {
            ext2fs_unmark_block_bitmap2(new_fs->block_map,
                                        unused.list[i]);
        }
    }
    unused.count = 0;
    if (old_fs) {
        write_groups();
    }
    ext2fs_close_inode_scan(scan);
}
