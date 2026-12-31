/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luksconv.c
 * PURPOSE:          Encrypts a volume where it is, see luksconv.h. Nothing here depends on
 *                   Windows.
 *
 * The header needs room at the start, so all the data move by "shift" bytes towards the
 * end, where the file system left twice that size. The format is the one of cryptsetup
 * (reencrypt --encrypt --reduce-device-size), it can continue what was begun here.
 *
 *      0        shift                          size-2*shift  size-shift   size
 *      | first  | the rest of the file system  | free        | free       |      before
 *      | header | the rest of the file system  | free        | first      |      begun
 *      | header | first | the rest of the file system        | random     |      done
 *
 * From the end to the start, a part is read, encrypted and written "shift" bytes further,
 * where everything is free or already copied. The header says which part is being written:
 * its source is only overwritten by the next part, once the header names that one. So
 * after a cut the part is simply written again.
 *
 * The header replaces the start of the file system, that can't be done at once. A record
 * in the free part has all that has to be written there, until the first part is copied.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "luksconv.h"
#include "lukspriv.h"
#include "argon2/argon2.h"

#define CV_HEADER           0x4000          /* each of the two headers */
#define CV_JSON             (CV_HEADER - 4096)
#define CV_SLOT             0x8000          /* the only key slot */
#define CV_SLOT_SIZE        258048
#define CV_STATE            (CV_SLOT + CV_SLOT_SIZE)    /* the area of the conversion */
#define CV_STATE_SIZE       4096
#define CV_START            (CV_STATE + CV_STATE_SIZE)  /* used at the start */
#define CV_KEY              64
#define CV_STRIPES          4000
#ifndef CV_DIGEST_TIME
#define CV_DIGEST_TIME      100000
#endif
#define CV_RECORD           "ExtLuks\1"
#define CV_ALIGN            4096

struct cv {
    const struct lk_disk   *disk;
    unsigned long long      shift;
    unsigned long long      end;            /* of the data to encrypt */
    unsigned long long      done;           /* encrypted from here to the end */
    unsigned long long      part, length;   /* being written, if length isn't 0 */
    unsigned long long      sequence;
    int                     valid[2];       /* the headers on the disk are usable */
    unsigned char           key[CV_KEY];
    unsigned int            key_size;
    unsigned char           header[CV_HEADER + 1];      /* the newest, ends with a zero */
};

/* disk **********************************************************************/

static int
cv_read(struct cv *c, unsigned long long offset, void *data, size_t size)
{
    return c->disk->read(c->disk->context, offset, data, size) ? LK_IO : LK_OK;
}

static int
cv_flush(struct cv *c)
{
    return c->disk->flush(c->disk->context) ? LK_IO : LK_OK;
}

static int
cv_random(struct cv *c, void *data, size_t size)
{
    return c->disk->random(c->disk->context, data, size) ? LK_IO : LK_OK;
}

/* written, on the disk and read again. Nothing that depends on this data may be
   overwritten before */
static int
cv_write(struct cv *c, unsigned long long offset, const unsigned char *data, size_t size,
         unsigned char *check)
{
    int rc;

    if (c->disk->write(c->disk->context, offset, data, size))
        return LK_IO;
    rc = cv_flush(c);
    if (!rc)
        rc = cv_read(c, offset, check, size);
    if (!rc && memcmp(check, data, size))
        rc = LK_VERIFY;
    return rc;
}

static int
cv_stop(struct cv *c)
{
    return c->disk->progress &&
           c->disk->progress(c->disk->context, c->end - c->done, c->end);
}

static void
cv_put64(unsigned char *p, unsigned long long n)
{
    int i;

    for (i = 0; i < 8; i++)
        p[i] = (unsigned char)(n >> (56 - 8 * i));
}

/* text **********************************************************************/

static char *
cv_json(struct cv *c)
{
    return (char *)c->header + 4096;
}

static void
cv_base64(char *out, const unsigned char *in, size_t size)
{
    static const char   digits[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t              i;

    for (i = 0; i < size; i += 3) {
        unsigned int n = (unsigned int)in[i] << 16 | (i + 1 < size ? in[i + 1] << 8 : 0) |
                         (i + 2 < size ? in[i + 2] : 0);

        *out++ = digits[n >> 18];
        *out++ = digits[n >> 12 & 63];
        *out++ = i + 1 < size ? digits[n >> 6 & 63] : '=';
        *out++ = i + 2 < size ? digits[n & 63] : '=';
    }
    *out = 0;
}

/* put another text at the place of one, that is in the JSON of the header */
static int
cv_replace(struct cv *c, const char *from, const char *to, const char *text)
{
    char   *json = cv_json(c), *start = json + (from - json);
    size_t  used = strlen(json), old = (size_t)(to - from), size = strlen(text);

    if (used - old + size >= CV_JSON)
        return LK_UNSUPPORTED;
    memmove(start + size, to, used - (size_t)(to - json) + 1);
    memcpy(start, text, size);
    used = strlen(json);
    memset(json + used, 0, CV_JSON - used);
    return LK_OK;
}

static int
cv_set(struct cv *c, const char *value, const char *text)
{
    return value ? cv_replace(c, value, js_skip(value, 0), text) : LK_INVALID;
}

/* the name of a member, given by js_next, starts after its quote */
static int
cv_remove(struct cv *c, const char *object, const char *name, const char *value)
{
    const char *start = name - 1, *end = js_skip(value, 0), *next = js_space(end);

    if (!object)
        return LK_INVALID;
    if (*next == ',')
        end = next + 1;
    else {
        while (start > object + 1 && start[-1] != ',' && start[-1] != '{')
            start--;
        if (start[-1] == ',')
            start--;
    }
    return cv_replace(c, start, end, "");
}

static const char *
cv_member(const char *object, const char *name, const char **found)
{
    const char *value = NULL;
    size_t      size = strlen(name);

    while ((value = js_next(object, value, found)) != NULL) {
        if (!strncmp(*found, name, size) && (*found)[size] == '"')
            return value;
    }
    return NULL;
}

/* the key slot that describes the conversion */
static const char *
cv_state_slot(const char *json, const char **name)
{
    const char *value = NULL, *slots = js_get(json, "keyslots");

    while ((value = js_next(slots, value, name)) != NULL) {
        if (js_is(js_get(value, "type"), "reencrypt"))
            return value;
    }
    return NULL;
}

/* the digest of a key slot or of a segment */
static const char *
cv_digest(const char *json, const char *list, const char *id, const char **name)
{
    const char *value = NULL, *digests = js_get(json, "digests");

    while ((value = js_next(digests, value, name)) != NULL) {
        if (js_has(js_get(value, list), id, strcspn(id, "\"")))
            return value;
    }
    return NULL;
}

/* header ********************************************************************/

/* both headers from the one in memory, with their checksums */
static int
cv_seal(struct cv *c, unsigned char *out)
{
    unsigned char  *h = out;
    int             i, rc;

    for (i = 0; i < 2; i++, h += CV_HEADER) {
        memcpy(h, c->header, CV_HEADER);
        memcpy(h, i ? "SKUL\xba\xbe" : "LUKS\xba\xbe", 6);
        cv_put64(h + 16, c->sequence);
        memset(h + 72, 0, 32);
        memcpy(h + 72, "sha256", 6);
        rc = cv_random(c, h + 104, 64);
        if (rc)
            return rc;
        cv_put64(h + 256, i ? CV_HEADER : 0);
        memset(h + 448, 0, 64);
        if (lk_hash(LK_SHA256, h, CV_HEADER, NULL, 0, h + 448))
            return LK_MEMORY;
    }
    return LK_OK;
}

/* one header is always good on the disk: a damaged one is written first */
static int
cv_commit(struct cv *c)
{
    unsigned char  *data = malloc(3 * CV_HEADER);
    int             first = c->valid[0] && !c->valid[1], i, n, rc;

    if (!data)
        return LK_MEMORY;
    c->sequence++;
    rc = cv_seal(c, data);
    for (i = 0; i < 2 && !rc; i++) {
        n = i ? !first : first;
        c->valid[n] = 0;
        rc = cv_write(c, (unsigned long long)n * CV_HEADER, data + n * CV_HEADER, CV_HEADER,
                      data + 2 * CV_HEADER);
        c->valid[n] = !rc;
    }
    free(data);
    return rc;
}

/* the newest of the two headers: LK_INVALID if there is none */
static int
cv_load(struct cv *c)
{
    unsigned char      *h = malloc(CV_HEADER + 1), hash[64];
    unsigned long long  sequence;
    const char         *end;
    int                 i, id, rc = LK_OK;

    if (!h)
        return LK_MEMORY;
    c->valid[0] = c->valid[1] = 0;
    c->sequence = 0;
    for (i = 0; i < 2 && !rc; i++) {
        rc = cv_read(c, (unsigned long long)i * CV_HEADER, h, CV_HEADER);
        if (rc)
            break;
        h[CV_HEADER] = 0;
        if (memcmp(h, i ? "SKUL\xba\xbe" : "LUKS\xba\xbe", 6) || lk_be16(h + 6) != 2 ||
            lk_be64(h + 8) != CV_HEADER || lk_be64(h + 256) != (i ? CV_HEADER : 0))
            continue;
        h[103] = 0;
        id = lk_hash_id((char *)h + 72);
        memcpy(hash, h + 448, 64);
        memset(h + 448, 0, 64);
        if (id) {
            unsigned char now[64];

            if (lk_hash(id, h, CV_HEADER, NULL, 0, now)) {
                rc = LK_MEMORY;
                break;
            }
            if (memcmp(now, hash, lk_hash_size(id)))
                continue;
        } else
            continue;
        end = js_skip((char *)h + 4096, 0);
        if (!end || *js_space((char *)h + 4096) != '{' || *js_space(end))
            continue;
        sequence = lk_be64(h + 16);
        if (sequence < c->sequence)
            continue;                       /* the other one is newer */
        if (sequence > c->sequence)
            c->valid[0] = 0;
        c->valid[i] = 1;
        c->sequence = sequence;
        memcpy(c->header, h, CV_HEADER + 1);
    }
    free(h);
    if (rc)
        return rc;
    return c->valid[0] || c->valid[1] ? LK_OK : LK_INVALID;
}

/* conversion ****************************************************************/

/* what the disk has now, as cryptsetup describes it, and what was or will be there */
static int
cv_segments(struct cv *c)
{
    char                text[2048], *p = text, *start = text, digest[32], *json = cv_json(c);
    const char         *name, *value, *id;
    unsigned long long  shift = c->shift, moved = c->disk->size - shift;
    unsigned long long  linear = c->length ? c->part : c->done;     /* not encrypted */
    unsigned long long  after = c->done;
    int                 n = 0, hot = -1, rest = -1, rc;

#define LEFT    (sizeof(text) - (size_t)(p - start))
#define CRYPT   "\"encryption\":\"aes-xts-plain64\",\"sector_size\":512"
    p += snprintf(p, LEFT, "{");
    if (linear)
        p += snprintf(p, LEFT, "\"%d\":{\"type\":\"linear\",\"offset\":\"%llu\",\"size\":\"%llu\"},",
                      n++, moved, linear < shift ? linear : shift);
    if (linear > shift)
        p += snprintf(p, LEFT, "\"%d\":{\"type\":\"linear\",\"offset\":\"%llu\",\"size\":\"%llu\"},",
                      n++, shift, linear - shift);
    if (c->length) {
        hot = n;
        p += snprintf(p, LEFT, "\"%d\":{\"type\":\"crypt\",\"offset\":\"%llu\",\"size\":\"%llu\","
                      "\"iv_tweak\":\"%llu\"," CRYPT ",\"flags\":[\"in-reencryption\"]},",
                      n++, shift + c->part, c->length, c->part / 512);
    }
    if (!after) {
        rest = n;
        p += snprintf(p, LEFT, "\"%d\":{\"type\":\"crypt\",\"offset\":\"%llu\",\"size\":\"dynamic\","
                      "\"iv_tweak\":\"0\"," CRYPT "},", n++, shift);
    } else if (after < c->end) {
        rest = n;
        p += snprintf(p, LEFT, "\"%d\":{\"type\":\"crypt\",\"offset\":\"%llu\",\"size\":\"%llu\","
                      "\"iv_tweak\":\"%llu\"," CRYPT "},",
                      n++, shift + after, c->end - after, after / 512);
    }
    p += snprintf(p, LEFT, "\"%d\":{\"type\":\"linear\",\"offset\":\"%llu\",\"size\":\"%llu\","
                  "\"flags\":[\"backup-moved-segment\"]},", n, moved, shift);
    p += snprintf(p, LEFT, "\"%d\":{\"type\":\"linear\",\"offset\":\"0\",\"size\":\"%llu\","
                  "\"flags\":[\"backup-previous\"]},", n + 1, c->end);
    p += snprintf(p, LEFT, "\"%d\":{\"type\":\"crypt\",\"offset\":\"%llu\",\"size\":\"dynamic\","
                  "\"iv_tweak\":\"0\"," CRYPT ",\"flags\":[\"backup-final\"]}}", n + 2, shift);
#undef LEFT
#undef CRYPT

    /* the digest of the final segment is the one of the key */
    for (value = NULL, id = NULL; (value = js_next(js_get(json, "segments"), value, &name)) != NULL; ) {
        if (js_has(js_get(value, "flags"), "backup-final", 12))
            id = name;
    }
    value = id ? cv_digest(json, "segments", id, &name) : NULL;
    if (!value)
        return LK_INVALID;
    p = digest;
    p += sprintf(p, "[\"%d\"", n + 2);
    if (hot >= 0)
        p += sprintf(p, ",\"%d\"", hot);
    if (rest >= 0)
        p += sprintf(p, ",\"%d\"", rest);
    sprintf(p, "]");
    rc = cv_set(c, js_get(value, "segments"), digest);
    if (!rc)
        rc = cv_set(c, js_get(json, "segments"), text);
    return rc;
}

/* what the digest of the conversion protects: the key, and values that don't change.
   As version 2 of cryptsetup, returns the size */
static size_t
cv_blob(struct cv *c, unsigned long long area, unsigned long long area_size,
        unsigned char *out)
{
    unsigned char *p = out;

#define TEXT(s)     (memcpy(p, s, sizeof(s) - 1), p += sizeof(s) - 1)
#define NUMBER(n)   (cv_put64(p, n), p += 8)
    TEXT("v2");
    memcpy(p, c->key, c->key_size);
    p += c->key_size;
    TEXT("encrypt" "backward" "datashift");
    NUMBER(area);
    NUMBER(area_size);
    NUMBER(c->shift);
    TEXT("linear");                         /* backup-previous */
    NUMBER(0);
    NUMBER(c->end);
    TEXT("crypt");                          /* backup-final */
    NUMBER(c->shift);
    TEXT("dynamic");
    NUMBER(0);
    TEXT("aes-xts-plain64");
    memcpy(p, "\0\0\2\0", 4);
    p += 4;
    TEXT("linear");                         /* backup-moved-segment */
    NUMBER(c->disk->size - c->shift);
    NUMBER(c->shift);
#undef TEXT
#undef NUMBER
    return (size_t)(p - out);
}

/* where a conversion is, from the header. Everything has to be as this code, or
   cryptsetup, would write it for this volume */
static int
cv_parse(struct cv *c)
{
    const char         *json = cv_json(c), *name, *value = NULL, *slot, *area, *mandatory;
    unsigned long long  shift, offset, size, next = 0, tweak;
    unsigned long long  moved = c->disk->size - c->shift;
    int                 previous = 0, final = 0, backup = 0, crypt = 0, linear = 0;

    mandatory = js_get(js_get(js_get(json, "config"), "requirements"), "mandatory");
    slot = cv_state_slot(json, &name);
    area = js_get(slot, "area");
    if (!mandatory || !js_is(js_next(mandatory, NULL, &name), "online-reencrypt-v2") ||
        js_next(mandatory, js_next(mandatory, NULL, &name), &name) ||
        !js_is(js_get(slot, "mode"), "encrypt") ||
        !js_is(js_get(slot, "direction"), "backward") ||
        !js_is(js_get(area, "type"), "datashift") ||
        !js_number(js_get(area, "shift_size"), &shift) || shift != c->shift)
        return LK_UNSUPPORTED;

    c->length = 0;
    c->done = c->end;
    while ((value = js_next(js_get(json, "segments"), value, &name)) != NULL) {
        const char *flags = js_get(value, "flags");
        int         dynamic = js_is(js_get(value, "size"), "dynamic");
        int         is_crypt = js_is(js_get(value, "type"), "crypt");

        size = 0;
        if (!js_number(js_get(value, "offset"), &offset) ||
            (!dynamic && !js_number(js_get(value, "size"), &size)) ||
            (!is_crypt && !js_is(js_get(value, "type"), "linear")))
            return LK_INVALID;
        if (is_crypt && (!js_is(js_get(value, "encryption"), "aes-xts-plain64") ||
                         !js_number(js_get(value, "sector_size"), &tweak) || tweak != 512 ||
                         !js_number(js_get(value, "iv_tweak"), &tweak)))
            return LK_UNSUPPORTED;

        if (js_has(flags, "backup-moved-segment", 20))
            backup = !is_crypt && offset == moved && size == shift;
        else if (js_has(flags, "backup-previous", 15))
            previous = !is_crypt && !offset && size == c->end;
        else if (js_has(flags, "backup-final", 12))
            final = is_crypt && offset == shift && dynamic && !tweak;
        else if (!is_crypt) {
            /* the first part, then the rest */
            if (crypt || linear > 1 || dynamic || offset != (linear ? shift : moved) ||
                (!linear && size > shift) || (linear && next != shift) || !size)
                return LK_INVALID;
            linear++;
            next += size;
        } else {
            if (offset != shift + next || tweak != next / 512 || next % 512 || crypt > 1 ||
                (dynamic && next))
                return LK_INVALID;
            crypt++;
            if (js_has(flags, "in-reencryption", 15)) {
                if (crypt != 1 || dynamic || !size || size > shift || size % 512)
                    return LK_INVALID;
                c->part = next;
                c->length = size;
                c->done = next + size;
            } else {
                if (c->length && next != c->done)
                    return LK_INVALID;
                c->done = next;
                if (dynamic)
                    next = c->end;
            }
            next += size;
        }
    }
    if (!backup || !previous || !final || next != c->end)
        return LK_INVALID;
    return LK_OK;
}

static int
cv_header_read(void *context, unsigned long long offset, void *data, size_t size)
{
    return cv_read(context, offset, data, size);
}

/* the key, from the passphrase */
static int
cv_unlock(struct cv *c, const char *pass, size_t pass_size)
{
    struct lk_volume    v;
    const char         *json = cv_json(c), *slot, *digest, *name;
    unsigned char       blob[256], salt[LK_MAX_SALT], wanted[LK_MAX_DIGEST], found[LK_MAX_DIGEST];
    unsigned long long  area, area_size;
    unsigned int        salt_size, size, time;
    char                hash[32];
    int                 rc, id;

    memset(&v, 0, sizeof(v));
    v.version = 2;
    rc = lk_parse_json(json, &v, 1);
    if (rc)
        return rc;
    if (v.key_size != 32 && v.key_size != 64)
        return LK_UNSUPPORTED;
    c->key_size = v.key_size;
    rc = lk_open(cv_header_read, c, &v, pass, pass_size, c->key);
    if (rc)
        return rc;

    /* a header changed by someone could have part of the disk left without encryption */
    slot = cv_state_slot(json, &name);
    digest = cv_digest(json, "keyslots", name, &name);
    if (!js_number(js_get(js_get(slot, "area"), "offset"), &area) ||
        !js_number(js_get(js_get(slot, "area"), "size"), &area_size) ||
        !js_is(js_get(digest, "type"), "pbkdf2") ||
        !js_string(js_get(digest, "hash"), hash, sizeof(hash)) || !(id = lk_hash_id(hash)) ||
        !js_number32(js_get(digest, "iterations"), &time) || !time ||
        !js_bytes(js_get(digest, "salt"), salt, sizeof(salt), &salt_size) ||
        !js_bytes(js_get(digest, "digest"), wanted, sizeof(wanted), &size) || size < 20)
        return LK_INVALID;
    if (lk_pbkdf2(id, (const char *)blob, cv_blob(c, area, area_size, blob), salt, salt_size,
                  time, found, size))
        rc = LK_MEMORY;
    else if (memcmp(wanted, found, size))
        rc = LK_INVALID;
    lk_wipe(blob, sizeof(blob));
    return rc;
}

/* start *********************************************************************/

static unsigned int
cv_le32(const unsigned char *p)
{
    return p[0] | (unsigned int)p[1] << 8 | (unsigned int)p[2] << 16 | (unsigned int)p[3] << 24;
}

/* a file system without anything left to do, that leaves enough room */
static int
cv_check_ext(struct cv *c)
{
    unsigned char       block[4096], *s = block + 1024;
    unsigned long long  blocks;
    unsigned int        bits;
    int                 rc = cv_read(c, 0, block, sizeof(block));

    if (rc)
        return rc;
    bits = cv_le32(s + 24);
    if (s[56] != 0x53 || s[57] != 0xEF || bits > 6)
        return LK_NOT_EXT;
    /* not valid, errors found, orphans, or a journal to be replayed */
    if ((s[58] & 3) != 1 || cv_le32(s + 232) || (cv_le32(s + 96) & 4))
        return LK_NOT_CLEAN;
    if (cv_le32(s + 96) & 8)
        return LK_NOT_EXT;                  /* only a journal */
    blocks = cv_le32(s + 4);
    if (cv_le32(s + 96) & 0x80)
        blocks |= (unsigned long long)cv_le32(s + 336) << 32;
    if (!blocks || blocks > c->end >> (10 + bits))
        return LK_TOO_LARGE;
    return LK_OK;
}

/* the opposite of lk_merge: the key can't be found again if a part of the area is erased */
static int
cv_split(struct cv *c, unsigned char *out)
{
    unsigned char   block[CV_KEY], digest[32], number[4] = { 0, 0, 0, 0 };
    unsigned int    i, j;
    int             rc = cv_random(c, out, CV_KEY * (CV_STRIPES - 1));

    memset(block, 0, sizeof(block));
    for (i = 0; i < CV_STRIPES - 1 && !rc; i++) {
        for (j = 0; j < CV_KEY; j++)
            block[j] ^= out[i * CV_KEY + j];
        for (j = 0; j < CV_KEY && !rc; j += 32) {
            number[3] = (unsigned char)(j / 32);
            if (lk_hash(LK_SHA256, number, 4, block + j, 32, digest))
                rc = LK_MEMORY;
            memcpy(block + j, digest, 32);
        }
    }
    for (j = 0; j < CV_KEY; j++)
        out[i * CV_KEY + j] = block[j] ^ c->key[j];
    lk_wipe(block, sizeof(block));
    return rc;
}

/* the start of the volume, CV_START bytes: headers and key slot */
static int
cv_make(struct cv *c, const struct lk_kdf *kdf, const char *pass, size_t pass_size,
        unsigned char *out)
{
    unsigned char   salt[3][32], digest[2][32], blob[256], derived[CV_KEY], id[16];
    char            t[5][48], *h = (char *)c->header;
    int             i, rc;

    c->key_size = CV_KEY;
    rc = cv_random(c, c->key, CV_KEY);
    if (!rc)
        rc = cv_random(c, salt, sizeof(salt));
    if (!rc)
        rc = cv_random(c, id, sizeof(id));
    if (rc)
        return rc;

    memset(out, 0, CV_START);
    rc = cv_split(c, out + CV_SLOT);
    if (!rc && argon2id_hash_raw(kdf->time, kdf->memory, kdf->lanes, pass, pass_size,
                                 salt[0], 32, derived, CV_KEY) != ARGON2_OK)
        rc = LK_MEMORY;
    if (!rc)
        rc = lk_encrypt(derived, CV_KEY, 0, 512, out + CV_SLOT, CV_KEY * CV_STRIPES);
    lk_wipe(derived, sizeof(derived));
    if (!rc && lk_pbkdf2(LK_SHA256, (char *)c->key, CV_KEY, salt[1], 32, CV_DIGEST_TIME,
                         digest[0], 32))
        rc = LK_MEMORY;
    if (!rc && lk_pbkdf2(LK_SHA256, (char *)blob, cv_blob(c, CV_STATE, CV_STATE_SIZE, blob),
                         salt[2], 32, CV_DIGEST_TIME, digest[1], 32))
        rc = LK_MEMORY;
    lk_wipe(blob, sizeof(blob));
    if (rc)
        return rc;

    for (i = 0; i < 3; i++)
        cv_base64(t[i], salt[i], 32);
    cv_base64(t[3], digest[0], 32);
    cv_base64(t[4], digest[1], 32);
    memset(h, 0, sizeof(c->header));
    c->header[7] = 2;                       /* version */
    cv_put64(c->header + 8, CV_HEADER);
    id[6] = (unsigned char)((id[6] & 15) | 64);
    id[8] = (unsigned char)((id[8] & 63) | 128);
    sprintf(h + 168, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7], id[8], id[9], id[10],
            id[11], id[12], id[13], id[14], id[15]);
    snprintf(cv_json(c), CV_JSON,
        "{\"keyslots\":{\"0\":{\"type\":\"luks2\",\"key_size\":%d,"
        "\"af\":{\"type\":\"luks1\",\"stripes\":%d,\"hash\":\"sha256\"},"
        "\"area\":{\"type\":\"raw\",\"offset\":\"%d\",\"size\":\"%d\","
        "\"encryption\":\"aes-xts-plain64\",\"key_size\":%d},"
        "\"kdf\":{\"type\":\"argon2id\",\"time\":%u,\"memory\":%u,\"cpus\":%u,\"salt\":\"%s\"}},"
        "\"1\":{\"type\":\"reencrypt\",\"key_size\":1,\"mode\":\"encrypt\","
        "\"direction\":\"backward\",\"priority\":0,\"area\":{\"type\":\"datashift\","
        "\"offset\":\"%d\",\"size\":\"%d\",\"shift_size\":\"%llu\"}}},"
        "\"tokens\":{},"
        "\"segments\":{\"0\":{\"type\":\"crypt\",\"flags\":[\"backup-final\"]}},"
        "\"digests\":{\"0\":{\"type\":\"pbkdf2\",\"keyslots\":[\"0\"],\"segments\":[\"0\"],"
        "\"hash\":\"sha256\",\"iterations\":%d,\"salt\":\"%s\",\"digest\":\"%s\"},"
        "\"1\":{\"type\":\"pbkdf2\",\"keyslots\":[\"1\"],\"segments\":[],"
        "\"hash\":\"sha256\",\"iterations\":%d,\"salt\":\"%s\",\"digest\":\"%s\"}},"
        "\"config\":{\"json_size\":\"%d\",\"keyslots_size\":\"%llu\","
        "\"requirements\":{\"mandatory\":[\"online-reencrypt-v2\"]}}}",
        CV_KEY, CV_STRIPES, CV_SLOT, CV_SLOT_SIZE, CV_KEY, kdf->time, kdf->memory, kdf->lanes,
        t[0], CV_STATE, CV_STATE_SIZE, c->shift, CV_DIGEST_TIME, t[1], t[3], CV_DIGEST_TIME,
        t[2], t[4], CV_JSON, c->shift - CV_SLOT);
    c->done = c->end;
    c->length = 0;
    c->sequence = 1;
    rc = cv_segments(c);
    if (!rc)
        rc = cv_seal(c, out);
    return rc;
}

/* the record: one block, then the start of the volume */
static void
cv_record(struct cv *c, unsigned char *block)
{
    memset(block, 0, CV_ALIGN);
    memcpy(block, CV_RECORD, 8);
    cv_put64(block + 8, c->disk->size);
    cv_put64(block + 16, c->shift);
}

static int
cv_find_record(struct cv *c, unsigned char *record)
{
    unsigned char   expected[CV_ALIGN];
    int             rc = cv_read(c, c->end, record, CV_ALIGN + CV_START);

    if (rc)
        return rc;
    cv_record(c, expected);
    if (lk_hash(LK_SHA256, record, 64, record + CV_ALIGN, CV_START, expected + 64))
        return LK_MEMORY;
    return memcmp(record, expected, CV_ALIGN) ? LK_INVALID : LK_OK;
}

/* the record is on the disk: put the headers at the start. Can be done again */
static int
cv_install(struct cv *c, const unsigned char *record, unsigned char *buffer)
{
    const unsigned char    *start = record + CV_ALIGN;
    int                     rc;

    /* first, at once: from here it isn't an ext volume for anyone */
    rc = cv_write(c, 0, start, c->disk->sector, buffer);
    /* key slot, and nothing left of the files up to the data */
    if (!rc) {
        unsigned char *all = calloc(1, (size_t)c->shift);

        if (!all)
            return LK_MEMORY;
        memcpy(all, start, CV_START);
        rc = cv_write(c, CV_SLOT, all + CV_SLOT, (size_t)c->shift - CV_SLOT, buffer);
        free(all);
    }
    if (!rc)
        rc = cv_write(c, CV_HEADER, start + CV_HEADER, CV_HEADER, buffer);
    if (!rc)
        rc = cv_write(c, 0, start, CV_HEADER, buffer);
    return rc;
}

static int
cv_start(struct cv *c, const struct lk_kdf *kdf, const char *pass, size_t pass_size,
         unsigned char *data, unsigned char *buffer)
{
    unsigned char  *record;
    int             rc;

    rc = cv_check_ext(c);
    if (rc)
        return rc;
    record = malloc(CV_ALIGN + CV_START);
    if (!record)
        return LK_MEMORY;
    rc = cv_make(c, kdf, pass, pass_size, record + CV_ALIGN);
    /* only free places are written until cv_install */
    if (!rc)
        rc = cv_read(c, 0, data, (size_t)c->shift);
    /* what the file system wrote last can still be in the cache of the disk */
    if (!rc)
        rc = cv_flush(c);
    if (!rc)
        rc = cv_write(c, c->disk->size - c->shift, data, (size_t)c->shift, buffer);
    if (!rc) {
        cv_record(c, record);
        if (lk_hash(LK_SHA256, record, 64, record + CV_ALIGN, CV_START, record + 64))
            rc = LK_MEMORY;
    }
    if (!rc)
        rc = cv_write(c, c->end, record, CV_ALIGN + CV_START, buffer);
    if (!rc)
        rc = cv_install(c, record, buffer);
    free(record);
    return rc;
}

/* parts *********************************************************************/

/* the part that the header names */
static int
cv_copy(struct cv *c, unsigned char *data, unsigned char *buffer)
{
    unsigned long long  from = c->part ? c->part : c->disk->size - c->shift;
    size_t              size = (size_t)c->length;
    int                 rc = cv_read(c, from, data, size);

    if (!rc)
        rc = lk_encrypt(c->key, c->key_size, c->part / 512, 512, data, size);
    if (!rc)
        rc = cv_write(c, c->part + c->shift, data, size, buffer);
    if (!rc) {
        c->done = c->part;
        c->length = 0;
    }
    return rc;
}

/* all is encrypted: erase the copy of the first part, then make it a usual volume */
static int
cv_finish(struct cv *c, unsigned char *data, unsigned char *buffer)
{
    char        text[256], *json = cv_json(c);
    const char *slot, *digest, *name = NULL, *digest_name = NULL, *value;
    int         rc;

    rc = cv_random(c, data, (size_t)c->shift);
    if (!rc)
        rc = cv_write(c, c->disk->size - c->shift, data, (size_t)c->shift, buffer);
    if (rc)
        return rc;

    slot = cv_state_slot(json, &name);
    digest = slot ? cv_digest(json, "keyslots", name, &digest_name) : NULL;
    if (!digest)
        return LK_INVALID;
    rc = cv_remove(c, js_get(json, "digests"), digest_name, digest);
    if (!rc) {
        slot = cv_state_slot(json, &name);
        rc = cv_remove(c, js_get(json, "keyslots"), name, slot);
    }
    if (!rc) {
        value = cv_member(js_get(json, "config"), "requirements", &name);
        rc = value ? cv_remove(c, js_get(json, "config"), name, value) : LK_INVALID;
    }
    if (rc)
        return rc;
    /* the last segments are still there, with the digest that is left */
    for (value = NULL; (value = js_next(js_get(json, "segments"), value, &name)) != NULL; ) {
        if (js_has(js_get(value, "flags"), "backup-final", 12))
            break;
    }
    digest = value ? cv_digest(json, "segments", name, &digest_name) : NULL;
    if (!digest)
        return LK_INVALID;
    snprintf(text, sizeof(text), "{\"0\":{\"type\":\"crypt\",\"offset\":\"%llu\","
             "\"size\":\"dynamic\",\"iv_tweak\":\"0\",\"encryption\":\"aes-xts-plain64\","
             "\"sector_size\":512}}", c->shift);
    rc = cv_set(c, js_get(digest, "segments"), "[\"0\"]");
    if (!rc)
        rc = cv_set(c, js_get(json, "segments"), text);
    if (!rc)
        rc = cv_commit(c);
    return rc;
}

/* the next part, never across the end of the first one, that is elsewhere */
static void
cv_next(struct cv *c)
{
    if (c->done > c->shift) {
        c->part = c->done - c->shift < c->shift ? c->shift : c->done - c->shift;
        c->length = c->done - c->part;
    } else {
        c->part = 0;
        c->length = c->done;
    }
}

static int
cv_run(struct cv *c, unsigned char *data, unsigned char *buffer)
{
    int rc = LK_OK;

    while (c->done && !rc) {
        if (!c->length) {
            if (cv_stop(c)) {
                /* nothing is being written: no part to repair */
                rc = cv_segments(c);
                if (!rc)
                    rc = cv_commit(c);
                return rc ? rc : LK_STOPPED;
            }
            cv_next(c);
            rc = cv_segments(c);
            if (!rc)
                rc = cv_commit(c);
        }
        if (!rc)
            rc = cv_copy(c, data, buffer);
    }
    /* the source of the last part is erased after the header doesn't need it */
    if (!rc)
        rc = cv_segments(c);
    if (!rc)
        rc = cv_commit(c);
    if (!rc)
        rc = cv_finish(c, data, buffer);
    if (!rc)
        cv_stop(c);
    return rc;
}

/* interface *****************************************************************/

static int
cv_open(struct cv *c, const struct lk_disk *disk, unsigned int shift)
{
    memset(c, 0, sizeof(*c));
    if (shift < CV_ALIGN + CV_START || shift % CV_ALIGN || disk->sector < 512 ||
        disk->sector > CV_ALIGN || CV_ALIGN % disk->sector || disk->size % disk->sector ||
        disk->size < 4ULL * shift)
        return LK_UNSUPPORTED;
    c->disk = disk;
    c->shift = shift;
    c->end = disk->size - 2ULL * shift;
    return LK_OK;
}

/* LK_OK: LUKS2, or begun if there is only the record (record isn't NULL then) */
static int
cv_look(struct cv *c, int *state, unsigned char **record)
{
    unsigned char  *block;
    const char     *name;
    int             rc = cv_load(c);

    *state = LK_CONVERT_NONE;
    *record = NULL;
    if (!rc) {
        /* the conversion can still be of another kind, or not of cryptsetup */
        *state = js_get(js_get(cv_json(c), "config"), "requirements") &&
                 cv_state_slot(cv_json(c), &name) ?
                 LK_CONVERT_BEGUN : LK_CONVERT_DONE;
        return LK_OK;
    }
    if (rc != LK_INVALID)
        return rc;

    block = malloc(CV_ALIGN + CV_START);
    if (!block)
        return LK_MEMORY;
    rc = cv_read(c, 0, block, CV_ALIGN);
    if (!rc && (!memcmp(block, "LUKS\xba\xbe", 6) || block[1024 + 56] != 0x53 ||
                block[1024 + 57] != 0xEF)) {
        rc = cv_find_record(c, block);
        if (!rc) {
            *state = LK_CONVERT_BEGUN;
            *record = block;
            return LK_OK;
        }
    }
    free(block);
    return rc == LK_INVALID ? LK_OK : rc;
}

int
lk_convert_state(const struct lk_disk *disk, unsigned int shift, int *state)
{
    struct cv      *c = malloc(sizeof(*c));
    unsigned char  *record = NULL;
    int             rc;

    *state = LK_CONVERT_NONE;
    if (!c)
        return LK_MEMORY;
    rc = cv_open(c, disk, shift);
    if (!rc)
        rc = cv_look(c, state, &record);
    free(record);
    free(c);
    return rc;
}

int
lk_convert(const struct lk_disk *disk, unsigned int shift, const struct lk_kdf *kdf,
           const char *pass, size_t pass_size)
{
    struct cv      *c = malloc(sizeof(*c));
    unsigned char  *data = malloc(shift), *buffer = malloc(shift), *record = NULL;
    int             rc = LK_MEMORY, state;

    if (!c || !data || !buffer)
        goto out;
    rc = cv_open(c, disk, shift);
    if (!rc)
        rc = cv_look(c, &state, &record);
    if (rc)
        goto out;
    if (state == LK_CONVERT_DONE) {
        /* cut between the last two writes: the second header is still the one before */
        rc = c->valid[0] && c->valid[1] ? LK_UNSUPPORTED : cv_commit(c);
        goto out;
    }
    if (record)
        rc = cv_install(c, record, buffer);
    else if (state == LK_CONVERT_NONE)
        rc = cv_start(c, kdf, pass, pass_size, data, buffer);
    if (!rc && (record || state == LK_CONVERT_NONE))
        rc = cv_load(c);
    if (!rc)
        rc = cv_parse(c);
    if (!rc)
        rc = cv_unlock(c, pass, pass_size);
    if (!rc)
        rc = cv_run(c, data, buffer);
out:
    if (data)
        lk_wipe(data, shift);
    if (c)
        lk_wipe(c, sizeof(*c));
    free(record);
    free(buffer);
    free(data);
    free(c);
    return rc;
}
