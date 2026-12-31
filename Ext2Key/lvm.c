/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             lvm.c
 * PURPOSE:          Logical volumes of Linux, see lvm.h. Nothing here depends on
 *                   Windows. All of it comes from the disk, it can contain anything.
 */

#include <stdlib.h>
#include <string.h>
#include "lvm.h"

#define LV_SECTOR           512
#define LV_MAX_DEPTH        16
#define LV_MAX_AREAS        8

static unsigned int
lv_le32(const unsigned char *p)
{
    return (unsigned int)p[3] << 24 | (unsigned int)p[2] << 16 | (unsigned int)p[1] << 8 | p[0];
}

static unsigned long long
lv_le64(const unsigned char *p)
{
    return (unsigned long long)lv_le32(p + 4) << 32 | lv_le32(p);
}

static unsigned int
lv_crc(const unsigned char *data, size_t size)
{
    unsigned int    crc = 0xf597a6cf;
    int             i;

    while (size--) {
        crc ^= *data++;
        for (i = 0; i < 8; i++)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320 : 0);
    }
    return crc;
}

/* description: name = value, and name { ... }. The text ends with a zero *****/

static const char *
tx_space(const char *p)
{
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        if (*p != '#')
            return p;
        while (*p && *p != '\n')
            p++;
    }
}

static const char *
tx_skip_string(const char *p)
{
    for (p++; *p && *p != '"'; p++) {
        if (*p == '\\' && !*++p)
            return NULL;
    }
    return *p ? p + 1 : NULL;
}

static int
tx_is_name(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '.' || c == '+' || c == '/';
}

static const char *
tx_skip_name(const char *p)
{
    while (tx_is_name(*p))
        p++;
    return p;
}

/* the end of an array or of a section, whose first character is at p, or NULL */
static const char *
tx_skip_block(const char *p)
{
    char    close[LV_MAX_DEPTH];
    int     depth = 0;

    do {
        p = tx_space(p);
        if (*p == '{' || *p == '[') {
            if (depth == LV_MAX_DEPTH)
                return NULL;
            close[depth++] = *p++ == '{' ? '}' : ']';
        } else if (*p == '"') {
            p = tx_skip_string(p);
            if (!p)
                return NULL;
        } else if (*p == '}' || *p == ']') {
            if (*p++ != close[--depth])
                return NULL;
        } else if (*p) {
            p++;
        } else {
            return NULL;
        }
    } while (depth);
    return p;
}

/* the next member of a section: its name, and its value or its section. p is after the
   one before, or after the { */
static const char *
tx_next(const char *p, const char **name, size_t *size, const char **value)
{
    p = tx_space(p);
    if (!tx_is_name(*p))
        return NULL;
    *name = p;
    p = tx_skip_name(p);
    *size = (size_t)(p - *name);
    p = tx_space(p);
    if (*p == '=')
        p = tx_space(p + 1);
    else if (*p != '{')
        return NULL;
    *value = p;
    if (*p == '{' || *p == '[')
        return tx_skip_block(p);
    if (*p == '"')
        return tx_skip_string(p);
    return tx_is_name(*p) ? tx_skip_name(p) : NULL;
}

/* section is at its {, or NULL */
static const char *
tx_get(const char *section, const char *wanted)
{
    const char *p, *name, *value;
    size_t      size;

    if (!section || *section != '{')
        return NULL;
    for (p = section + 1; (p = tx_next(p, &name, &size, &value)) != NULL; ) {
        if (size == strlen(wanted) && !memcmp(name, wanted, size))
            return value;
    }
    return NULL;
}

static int
tx_number(const char *value, unsigned long long *number)
{
    if (!value || *value < '0' || *value > '9')
        return 0;
    for (*number = 0; *value >= '0' && *value <= '9'; value++) {
        if (*number > (~0ULL - 9) / 10)
            return 0;
        *number = *number * 10 + (unsigned long long)(*value - '0');
    }
    return !tx_is_name(*value);
}

static int
tx_is(const char *value, const char *text)
{
    size_t size = strlen(text);

    return value && *value == '"' && !strncmp(value + 1, text, size) && value[1 + size] == '"';
}

/* is this string in the array? */
static int
tx_has(const char *array, const char *text)
{
    const char *p;

    if (!array || *array != '[')
        return 0;
    for (p = tx_space(array + 1); *p == '"'; p = tx_space(p + 1)) {
        if (tx_is(p, text))
            return 1;
        p = tx_skip_string(p);
        if (!p)
            return 0;
        p = tx_space(p);
        if (*p != ',')
            return 0;
    }
    return 0;
}

/* identifiers are written with -, that isn't part of them */
static int
tx_id(const char *value, char *id)
{
    int i = 0;

    if (!value || *value != '"')
        return 0;
    for (value++; *value && *value != '"'; value++) {
        if (*value == '-')
            continue;
        if (i == LV_ID_SIZE)
            return 0;
        id[i++] = *value;
    }
    id[i] = 0;
    return i == LV_ID_SIZE;
}

static void
tx_copy(char *out, size_t max, const char *in, size_t size)
{
    if (size >= max)
        size = max - 1;
    memcpy(out, in, size);
    out[size] = 0;
}

/* volumes *******************************************************************/

/* a snapshot keeps the data that is replaced in the volume it was made from: Linux has to
   do it for each write */
static int
lv_is_origin(const char *volumes, const char *volume, size_t size)
{
    const char     *p = volumes + 1, *value, *name, *segment;
    char            found[128], own[128];
    size_t          length;

    if (size >= sizeof(own))
        return 1;
    tx_copy(own, sizeof(own), volume, size);
    while ((p = tx_next(p, &name, &length, &value)) != NULL) {
        if (*value != '{')
            continue;
        for (segment = value + 1; (segment = tx_next(segment, &name, &length, &value)) != NULL; ) {
            if (*value != '{')
                continue;
            tx_copy(found, sizeof(found), name, length);
            if (!strncmp(found, "segment", 7) && (tx_is(tx_get(value, "origin"), own) ||
                                                 tx_is(tx_get(value, "external_origin"), own)))
                return 1;
        }
    }
    return 0;
}

/* 1: all the data of the volume is on this disk, without any transformation */
static int
lv_add(const char *json, const char *disk, unsigned long long extent, unsigned long long start,
       unsigned long long extents, unsigned long long disk_size, struct lv_group *g,
       struct lv_volume *v)
{
    unsigned long long  count, first, length, stripes, at, next = 0;
    unsigned int        i, j;
    char                name[24];

    if (!tx_has(tx_get(json, "status"), "VISIBLE") || !tx_id(tx_get(json, "id"), v->id) ||
        !tx_number(tx_get(json, "segment_count"), &count) || !count ||
        count > LV_MAX_SEGMENTS - g->segments)
        return 0;

    v->first = g->segments;
    v->count = 0;
    v->size = 0;
    for (i = 1; i <= count; i++) {
        struct lv_segment  *s = &g->segment[v->first + v->count];
        const char         *segment, *where, *p;
        unsigned int        n = i;

        /* segment1, segment2... in the order of the volume */
        for (j = 8; n; n /= 10)
            name[--j] = (char)('0' + n % 10);
        memmove(name + 7, name + j, 8 - j);
        name[7 + 8 - j] = 0;
        memcpy(name, "segment", 7);
        segment = tx_get(json, name);

        if (!tx_is(tx_get(segment, "type"), "striped") ||
            !tx_number(tx_get(segment, "stripe_count"), &stripes) || stripes != 1 ||
            !tx_number(tx_get(segment, "start_extent"), &first) || first != next ||
            !tx_number(tx_get(segment, "extent_count"), &length) || !length)
            return 0;
        where = tx_get(segment, "stripes");
        if (!where || *where != '[')
            return 0;
        p = tx_space(where + 1);
        if (!tx_is(p, disk))
            return 0;               /* on another disk */
        p = tx_space(tx_skip_string(p));
        if (*p != ',' || !tx_number(tx_space(p + 1), &at) || length > extents ||
            at > extents - length)
            return 0;

        s->offset = start + at * extent;
        s->size = length * extent;
        /* the driver wants whole pages: always so, except with odd options of vgcreate */
        if (s->offset > disk_size || s->size > disk_size - s->offset ||
            ((s->offset | s->size) & 4095))
            return 0;
        next += length;
        v->size += s->size;
        /* one piece, if it goes on where the one before ends */
        if (v->count && s[-1].offset + s[-1].size == s->offset)
            s[-1].size += s->size;
        else
            v->count++;
    }
    g->segments += v->count;
    return 1;
}

static int
lv_parse(const char *text, const char *id, unsigned long long disk_size, struct lv_group *g)
{
    const char         *p, *name, *value, *group = NULL, *section, *disk = NULL;
    int                 read_only;
    unsigned long long  extent, start, extents;
    size_t              size;
    char                found[LV_ID_SIZE + 1], disk_name[64];

    /* the group is the only section of the first level */
    for (p = text; (p = tx_next(p, &name, &size, &value)) != NULL; ) {
        if (*value == '{' && !group) {
            group = value;
            tx_copy(g->name, sizeof(g->name), name, size);
        }
    }
    if (!tx_number(tx_get(group, "extent_size"), &extent) || !extent || extent > 1ULL << 40)
        return LV_INVALID;

    section = tx_get(group, "physical_volumes");
    if (section && *section == '{') {
        for (p = section + 1; (p = tx_next(p, &name, &size, &value)) != NULL; ) {
            if (tx_id(tx_get(value, "id"), found) && !strcmp(found, id) &&
                size < sizeof(disk_name)) {
                disk = value;
                tx_copy(disk_name, sizeof(disk_name), name, size);
            }
        }
    }
    if (!tx_number(tx_get(disk, "pe_start"), &start) || start > 1ULL << 50 ||
        !tx_number(tx_get(disk, "pe_count"), &extents) ||
        extents > disk_size / LV_SECTOR / extent)
        return LV_INVALID;

    read_only = !tx_has(tx_get(group, "status"), "WRITE") ||
                !tx_has(tx_get(group, "status"), "RESIZEABLE") ||
                tx_has(tx_get(group, "status"), "EXPORTED");

    section = tx_get(group, "logical_volumes");
    if (section && *section == '{') {
        for (p = section + 1; (p = tx_next(p, &name, &size, &value)) != NULL; ) {
            struct lv_volume *v = &g->volume[g->volumes];

            if (*value != '{')
                continue;
            if (g->volumes == LV_MAX_VOLUMES ||
                !lv_add(value, disk_name, extent * LV_SECTOR, start * LV_SECTOR, extents,
                        disk_size, g, v)) {
                g->skipped++;
                continue;
            }
            tx_copy(v->name, sizeof(v->name), name, size);
            v->read_only = read_only || !tx_has(tx_get(value, "status"), "WRITE") ||
                           tx_has(tx_get(value, "status"), "LOCKED") ||
                           lv_is_origin(section, name, size);
            g->volumes++;
        }
    }
    return LV_OK;
}

/* the description is in a circular area, after its header */
static int
lv_open_area(lv_read read, void *context, unsigned long long offset, unsigned long long size,
             const char *id, unsigned long long disk_size, struct lv_group *g)
{
    static const char   magic[] = " LVM2 x[5A%r0N*>";
    unsigned char       header[LV_SECTOR];
    unsigned long long  start, length, part;
    unsigned int        crc;
    char               *text;
    int                 rc = LV_INVALID;

    if (size <= LV_SECTOR || read(context, offset, header, sizeof(header)) ||
        lv_le32(header) != lv_crc(header + 4, sizeof(header) - 4) ||
        memcmp(header + 4, magic, 16) || lv_le32(header + 20) != 1 ||
        lv_le64(header + 24) != offset || lv_le64(header + 32) != size)
        return LV_INVALID;
    start = lv_le64(header + 40);
    length = lv_le64(header + 48);
    crc = lv_le32(header + 56);
    if (start < LV_SECTOR || start >= size || !length || length > size - LV_SECTOR ||
        length > LV_MAX_TEXT || (lv_le32(header + 60) & 1))
        return LV_INVALID;

    text = malloc((size_t)length + 1);
    if (!text)
        return LV_MEMORY;
    part = length < size - start ? length : size - start;
    if (!read(context, offset + start, text, (size_t)part) &&
        (part == length || !read(context, offset + LV_SECTOR, text + part, (size_t)(length - part))) &&
        lv_crc((unsigned char *)text, (size_t)length) == crc) {
        text[length] = 0;
        rc = lv_parse(text, id, disk_size, g);
    }
    free(text);
    return rc;
}

/* the memory of Linux is in one of the volumes: once started, it goes on with the file
   systems that were open, and what is written to them until then would damage them */
static void
lv_check_swap(lv_read read, void *context, struct lv_group *g)
{
    static const char *const    names[] = { "S1SUSPEND", "S2SUSPEND", "ULSUSPEND",
                                            "LINHIB0001", "\xed\xc3\x02\xe9\x98\x56\xe5\x0c" };
    unsigned char               page[4096];
    unsigned int                i, j;

    for (i = 0; i < g->volumes; i++) {
        if (g->volume[i].size < sizeof(page) ||
            read(context, g->segment[g->volume[i].first].offset, page, sizeof(page)))
            continue;
        for (j = 0; j < sizeof(names) / sizeof(names[0]); j++) {
            size_t size = strlen(names[j]) < 10 ? strlen(names[j]) : 10;

            if (!memcmp(page + sizeof(page) - 10, names[j], size))
                g->hibernated = 1;
        }
    }
    for (i = 0; i < g->volumes && g->hibernated; i++)
        g->volume[i].read_only = 1;
}

int
lv_open(lv_read read, void *context, struct lv_group *g)
{
    unsigned char       label[LV_SECTOR];
    unsigned long long  size, offset;
    unsigned int        sector, at, i, areas = 0;
    char                id[LV_ID_SIZE + 1];
    int                 rc = LV_INVALID;

    for (sector = 0; sector < 4; sector++) {
        if (read(context, (unsigned long long)sector * LV_SECTOR, label, sizeof(label)))
            return LV_INVALID;
        if (!memcmp(label, "LABELONE", 8) && lv_le64(label + 8) == sector &&
            lv_le32(label + 16) == lv_crc(label + 20, sizeof(label) - 20) &&
            !memcmp(label + 24, "LVM2 001", 8))
            break;
    }
    at = sector < 4 ? lv_le32(label + 20) : 0;
    if (at < 32 || at > LV_SECTOR - LV_ID_SIZE - 8 - 16)
        return LV_INVALID;
    memcpy(id, label + at, LV_ID_SIZE);
    id[LV_ID_SIZE] = 0;
    size = lv_le64(label + at + LV_ID_SIZE);

    /* two lists, each one ends with a zero: the data, then the descriptions */
    for (at += LV_ID_SIZE + 8, i = 0; at + 16 <= LV_SECTOR && areas < LV_MAX_AREAS; at += 16) {
        offset = lv_le64(label + at);
        if (!offset) {
            if (i++)
                break;
        } else if (i) {
            areas++;
            memset(g, 0, sizeof(*g));
            rc = lv_open_area(read, context, offset, lv_le64(label + at + 8), id, size, g);
            if (rc != LV_INVALID)
                break;
        }
    }
    if (rc == LV_OK)
        lv_check_swap(read, context, g);
    return rc;
}
