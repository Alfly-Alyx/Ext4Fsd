/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luks.c
 * PURPOSE:          Volume key of a LUKS volume, see luks.h. Nothing here depends on
 *                   Windows. The header comes from the disk, it can contain anything.
 */

#include <stdlib.h>
#include <string.h>
#include "luks.h"
#include "lukspriv.h"
#include "argon2/argon2.h"

/* limits of what a damaged header can ask for */
#define LK_MAX_MEMORY       (4 * 1024 * 1024)   /* KB, the limit of cryptsetup */
#define LK_MAX_TIME         1000
#define LK_MAX_LANES        64
#define LK_MAX_JSON         (4 * 1024 * 1024)
#define LK_MAX_DEPTH        16
#define LK_STRIPES          4000

void
lk_wipe(void *data, size_t size)
{
    volatile unsigned char *p = data;

    while (size--)
        *p++ = 0;
}

unsigned int
lk_be16(const unsigned char *p)
{
    return (unsigned int)p[0] << 8 | p[1];
}

unsigned int
lk_be32(const unsigned char *p)
{
    return (unsigned int)p[0] << 24 | (unsigned int)p[1] << 16 | (unsigned int)p[2] << 8 | p[3];
}

unsigned long long
lk_be64(const unsigned char *p)
{
    return (unsigned long long)lk_be32(p) << 32 | lk_be32(p + 4);
}

unsigned int
lk_hash_size(int hash)
{
    return hash == LK_SHA1 ? 20 : hash == LK_SHA256 ? 32 : hash == LK_SHA512 ? 64 : 0;
}

int
lk_hash_id(const char *name)
{
    if (!strcmp(name, "sha256"))
        return LK_SHA256;
    if (!strcmp(name, "sha512"))
        return LK_SHA512;
    if (!strcmp(name, "sha1"))
        return LK_SHA1;
    return 0;
}

/* text of the header, that may not be terminated */
static void
lk_text(char *out, const unsigned char *in, size_t size)
{
    size_t i;

    for (i = 0; i < size && in[i]; i++)
        out[i] = (char)in[i];
    out[i] = 0;
}

/* XTS ***********************************************************************/

static int
lk_xts(const unsigned char *key, size_t key_size, unsigned long long tweak,
       unsigned int sector_size, unsigned char *data, size_t size, int encrypt)
{
    unsigned char  *mask, *t;
    size_t          half = key_size / 2, i;
    unsigned int    j, carry, next;
    int             rc;

    if ((key_size != 32 && key_size != 64) || size % sector_size)
        return LK_INVALID;
    mask = malloc(size ? size : 1);
    if (!mask)
        return LK_MEMORY;

    /* the masks of the first blocks of all sectors, then the others of each sector */
    memset(mask, 0, size);
    for (i = 0; i < size; i += sector_size, tweak += sector_size / 512) {
        for (j = 0; j < 8; j++)
            mask[i / sector_size * 16 + j] = (unsigned char)(tweak >> (8 * j));
    }
    rc = lk_aes(key + half, half, mask, size / sector_size * 16, 1);
    for (i = size / sector_size; i-- > 0; )
        memmove(mask + i * sector_size, mask + i * 16, 16);
    for (i = 0; i < size; i += 16) {
        t = mask + i;
        if (i % sector_size) {
            for (j = 0, carry = 0; j < 16; j++) {
                next = t[(int)j - 16] >> 7;
                t[j] = (unsigned char)(t[(int)j - 16] << 1 | carry);
                carry = next;
            }
            if (carry)
                t[0] ^= 0x87;
        }
    }
    for (i = 0; i < size; i++)
        data[i] ^= mask[i];
    if (!rc)
        rc = lk_aes(key, half, data, size, encrypt);
    for (i = 0; i < size; i++)
        data[i] ^= mask[i];

    lk_wipe(mask, size);
    free(mask);
    return rc ? LK_MEMORY : LK_OK;
}

int
lk_decrypt(const unsigned char *key, size_t key_size, unsigned long long tweak,
           unsigned int sector_size, unsigned char *data, size_t size)
{
    return lk_xts(key, key_size, tweak, sector_size, data, size, 0);
}

int
lk_encrypt(const unsigned char *key, size_t key_size, unsigned long long tweak,
           unsigned int sector_size, unsigned char *data, size_t size)
{
    return lk_xts(key, key_size, tweak, sector_size, data, size, 1);
}

/* LUKS1 *********************************************************************/

static int
lk_open_header1(const unsigned char *h, struct lk_volume *v)
{
    char            name[33], mode[33], hash[33];
    unsigned int    i;
    int             id;

    lk_text(name, h + 8, 32);
    lk_text(mode, h + 40, 32);
    lk_text(hash, h + 72, 32);
    lk_text(v->uuid, h + 168, 40);

    id = lk_hash_id(hash);
    v->version = 1;
    v->offset = (unsigned long long)lk_be32(h + 104) * 512;
    v->sector_size = 512;
    v->key_size = lk_be32(h + 108);
    if (strcmp(name, "aes") || strcmp(mode, "xts-plain64") || !id ||
        (v->key_size != 32 && v->key_size != 64))
        return LK_UNSUPPORTED;
    if (!v->offset)
        return LK_INVALID;          /* a header without its data */

    v->digest_hash = id;
    v->digest_size = 20;
    memcpy(v->digest, h + 112, 20);
    v->digest_salt_size = 32;
    memcpy(v->digest_salt, h + 132, 32);
    v->digest_iterations = lk_be32(h + 164);
    if (!v->digest_iterations)
        return LK_INVALID;

    for (i = 0; i < 8; i++) {
        const unsigned char *k = h + 208 + 48 * i;
        struct lk_slot      *s = &v->slot[v->slots];

        if (lk_be32(k) != 0x00AC71F3)
            continue;
        s->kdf = LK_PBKDF2;
        s->kdf_hash = s->af_hash = id;
        s->time = lk_be32(k + 4);
        memcpy(s->salt, k + 8, 32);
        s->salt_size = 32;
        s->offset = (unsigned long long)lk_be32(k + 40) * 512;
        s->stripes = lk_be32(k + 44);
        s->key_size = s->area_key_size = v->key_size;
        if (!s->time || s->stripes != LK_STRIPES || s->offset < 592 ||
            s->offset + (unsigned long long)s->key_size * s->stripes > v->offset)
            return LK_INVALID;
        v->slots++;
    }
    return LK_OK;
}

/* JSON of LUKS2: only what is needed to find values by their name. The text ends with
   a zero ******************************************************************/

const char *
js_space(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
        p++;
    return p;
}

static const char *
js_skip_string(const char *p)
{
    if (*p++ != '"')
        return NULL;
    while (*p && *p != '"') {
        if (*p == '\\' && !*++p)
            return NULL;
        p++;
    }
    return *p ? p + 1 : NULL;
}

/* the end of a value, or NULL */
const char *
js_skip(const char *p, int depth)
{
    char close;

    p = js_space(p);
    if (*p == '"')
        return js_skip_string(p);
    if (*p != '{' && *p != '[') {
        const char *start = p;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') ||
               *p == '-' || *p == '+' || *p == '.' || *p == 'E')
            p++;
        return p == start ? NULL : p;
    }
    if (depth >= LK_MAX_DEPTH)
        return NULL;
    close = *p == '{' ? '}' : ']';
    p = js_space(p + 1);
    if (*p == close)
        return p + 1;
    for (;;) {
        if (close == '}') {
            p = js_skip_string(js_space(p));
            if (!p)
                return NULL;
            p = js_space(p);
            if (*p++ != ':')
                return NULL;
        }
        p = js_skip(p, depth + 1);
        if (!p)
            return NULL;
        p = js_space(p);
        if (*p == close)
            return p + 1;
        if (*p++ != ',')
            return NULL;
    }
}

/* the members of an object or an array, whose text was checked by js_skip: value is 0
   at the first call. The name isn't set for an array */
const char *
js_next(const char *object, const char *value, const char **name)
{
    const char *p;

    if (!object || (*object != '{' && *object != '['))
        return NULL;
    p = js_space(value ? js_skip(value, 0) : object + 1);
    if (*p == '}' || *p == ']')
        return NULL;
    if (value)
        p = js_space(p + 1);
    if (*object == '{') {
        *name = p + 1;
        p = js_space(js_space(js_skip_string(p)) + 1);
    }
    return p;
}

const char *
js_get(const char *object, const char *name)
{
    const char *value = NULL, *found;
    size_t      size = strlen(name);

    while ((value = js_next(object, value, &found)) != NULL) {
        if (object[0] == '{' && !strncmp(found, name, size) && found[size] == '"')
            return value;
    }
    return NULL;
}

/* a string, without \ (cryptsetup writes / as \/) */
int
js_string(const char *value, char *out, size_t size)
{
    size_t i = 0;

    if (!value || *value != '"')
        return 0;
    for (value++; *value != '"'; value++) {
        if (*value == '\\')
            value++;
        if (i + 1 >= size)
            return 0;
        out[i++] = *value;
    }
    out[i] = 0;
    return 1;
}

int
js_is(const char *value, const char *text)
{
    char buffer[64];

    return js_string(value, buffer, sizeof(buffer)) && !strcmp(buffer, text);
}

/* a number, as a number or in a string (values of 64 bits) */
int
js_number(const char *value, unsigned long long *number)
{
    int quote;

    if (!value)
        return 0;
    quote = *value == '"';
    value += quote;
    if (*value < '0' || *value > '9')
        return 0;
    for (*number = 0; *value >= '0' && *value <= '9'; value++) {
        if (*number > (~0ULL - 9) / 10)
            return 0;
        *number = *number * 10 + (unsigned long long)(*value - '0');
    }
    return quote ? *value == '"' : *value != '.' && *value != 'e' && *value != 'E';
}

int
js_number32(const char *value, unsigned int *number)
{
    unsigned long long n;

    if (!js_number(value, &n) || n > 0xffffffffULL)
        return 0;
    *number = (unsigned int)n;
    return 1;
}

static int
js_hash(const char *value)
{
    char name[32];

    return js_string(value, name, sizeof(name)) ? lk_hash_id(name) : 0;
}

/* base64 */
int
js_bytes(const char *value, unsigned char *out, size_t max, unsigned int *size)
{
    char            text[4 * LK_MAX_SALT];
    const char     *p;
    unsigned int    bits = 0, count = 0, digit;

    *size = 0;
    if (!js_string(value, text, sizeof(text)))
        return 0;
    for (p = text; *p && *p != '='; p++) {
        if (*p >= 'A' && *p <= 'Z')
            digit = (unsigned int)(*p - 'A');
        else if (*p >= 'a' && *p <= 'z')
            digit = (unsigned int)(*p - 'a' + 26);
        else if (*p >= '0' && *p <= '9')
            digit = (unsigned int)(*p - '0' + 52);
        else if (*p == '+')
            digit = 62;
        else if (*p == '/')
            digit = 63;
        else
            return 0;
        bits = (bits << 6 | digit) & 0xffffff;
        count += 6;
        if (count >= 8) {
            count -= 8;
            if (*size >= max)
                return 0;
            out[(*size)++] = (unsigned char)(bits >> count);
        }
    }
    return *size != 0;
}

/* LUKS2 *********************************************************************/

/* 1: usable, 0: not */
static int
lk_parse_slot(const char *json, unsigned int key_size, struct lk_slot *s)
{
    const char         *af = js_get(json, "af"), *area = js_get(json, "area");
    const char         *kdf = js_get(json, "kdf");
    unsigned long long  size, priority;

    memset(s, 0, sizeof(*s));
    if (js_number(js_get(json, "priority"), &priority) && !priority)
        return 0;               /* only when it is asked for */
    if (!js_is(js_get(json, "type"), "luks2") ||
        !js_number32(js_get(json, "key_size"), &s->key_size) || s->key_size != key_size ||
        !js_is(js_get(af, "type"), "luks1") ||
        !js_number32(js_get(af, "stripes"), &s->stripes) || s->stripes != LK_STRIPES ||
        !(s->af_hash = js_hash(js_get(af, "hash"))) ||
        !js_is(js_get(area, "type"), "raw") ||
        !js_is(js_get(area, "encryption"), "aes-xts-plain64") ||
        !js_number32(js_get(area, "key_size"), &s->area_key_size) ||
        (s->area_key_size != 32 && s->area_key_size != 64) ||
        !js_number(js_get(area, "offset"), &s->offset) ||
        !js_number(js_get(area, "size"), &size) ||
        size < (unsigned long long)s->key_size * s->stripes ||
        s->offset > (1ULL << 32) ||
        !js_bytes(js_get(kdf, "salt"), s->salt, sizeof(s->salt), &s->salt_size))
        return 0;

    if (js_is(js_get(kdf, "type"), "pbkdf2")) {
        s->kdf = LK_PBKDF2;
        s->kdf_hash = js_hash(js_get(kdf, "hash"));
        return s->kdf_hash && js_number32(js_get(kdf, "iterations"), &s->time) && s->time;
    }
    s->kdf = js_is(js_get(kdf, "type"), "argon2id") ? LK_ARGON2ID :
             js_is(js_get(kdf, "type"), "argon2i") ? LK_ARGON2I : 0;
    return s->kdf && js_number32(js_get(kdf, "time"), &s->time) &&
           js_number32(js_get(kdf, "memory"), &s->memory) &&
           js_number32(js_get(kdf, "cpus"), &s->lanes) &&
           s->time && s->time <= LK_MAX_TIME && s->memory <= LK_MAX_MEMORY &&
           s->lanes && s->lanes <= LK_MAX_LANES && s->salt_size >= 8;
}

/* is the name in this array? */
int
js_has(const char *array, const char *name, size_t size)
{
    const char *value = NULL, *unused;

    while (array && *array == '[' && (value = js_next(array, value, &unused)) != NULL) {
        if (*value == '"' && !strncmp(value + 1, name, size) && value[1 + size] == '"')
            return 1;
    }
    return 0;
}

int
lk_parse_json(const char *json, struct lk_volume *v, int converting)
{
    const char         *value, *name, *name2, *segment = NULL, *segment_name = NULL;
    const char         *digest = NULL, *slot, *end;
    unsigned int        count = 0;

    json = js_space(json);
    end = js_skip(json, 0);
    if (!end || *json != '{' || *js_space(end))
        return LK_INVALID;

    /* being encrypted again, or something newer that has to be known */
    value = js_get(js_get(js_get(json, "config"), "requirements"), "mandatory");
    if (!converting && value && js_next(value, NULL, &name))
        return LK_UNSUPPORTED;
    v->discard = js_has(js_get(js_get(json, "config"), "flags"), "allow-discards", 14);

    for (value = NULL; (value = js_next(js_get(json, "segments"), value, &name)) != NULL; ) {
        if (converting && !js_has(js_get(value, "flags"), "backup-final", 12))
            continue;
        segment = value;
        segment_name = name;
        count++;
    }
    if (count != 1 || !js_is(js_get(segment, "type"), "crypt") || js_get(segment, "integrity") ||
        (js_get(segment, "flags") && !converting) ||
        !js_is(js_get(segment, "encryption"), "aes-xts-plain64"))
        return LK_UNSUPPORTED;
    if (!js_number(js_get(segment, "offset"), &v->offset) || !v->offset || v->offset % 512 ||
        !js_number(js_get(segment, "iv_tweak"), &v->tweak) ||
        !js_number32(js_get(segment, "sector_size"), &v->sector_size))
        return LK_INVALID;
    if (v->sector_size != 512 && v->sector_size != 1024 && v->sector_size != 2048 &&
        v->sector_size != 4096)
        return LK_INVALID;
    if (!js_is(js_get(segment, "size"), "dynamic") &&
        (!js_number(js_get(segment, "size"), &v->size) || !v->size || v->size % v->sector_size))
        return LK_INVALID;

    for (value = NULL; (value = js_next(js_get(json, "digests"), value, &name)) != NULL; ) {
        if (js_has(js_get(value, "segments"), segment_name, strcspn(segment_name, "\"")))
            digest = value;
    }
    if (!digest)
        return LK_INVALID;
    if (!js_is(js_get(digest, "type"), "pbkdf2") ||
        !(v->digest_hash = js_hash(js_get(digest, "hash"))))
        return LK_UNSUPPORTED;
    if (!js_number32(js_get(digest, "iterations"), &v->digest_iterations) ||
        !v->digest_iterations ||
        !js_bytes(js_get(digest, "salt"), v->digest_salt, sizeof(v->digest_salt),
                  &v->digest_salt_size) ||
        !js_bytes(js_get(digest, "digest"), v->digest, sizeof(v->digest), &v->digest_size) ||
        v->digest_size < 20)
        return LK_INVALID;

    /* the size of the key is only in the slots */
    slot = js_get(json, "keyslots");
    for (value = NULL; (value = js_next(slot, value, &name2)) != NULL; ) {
        unsigned int size;

        if (!js_has(js_get(digest, "keyslots"), name2, strcspn(name2, "\"")))
            continue;
        if (!js_number32(js_get(value, "key_size"), &size) || (size != 32 && size != 64) ||
            (v->key_size && size != v->key_size) || v->slots == LK_MAX_SLOTS ||
            !lk_parse_slot(value, size, &v->slot[v->slots])) {
            v->skipped++;
            continue;
        }
        v->key_size = size;
        v->slots++;
    }
    return LK_OK;
}

/* one of the two headers */
static int
lk_open_header2(lk_read read, void *context, const unsigned char *first,
                unsigned long long offset, struct lk_volume *v)
{
    unsigned char       hash[64];
    unsigned char      *h;
    unsigned long long  size = lk_be64(first + 8);
    char                name[33];
    int                 id, rc = LK_INVALID;

    if (memcmp(first, offset ? "SKUL\xba\xbe" : "LUKS\xba\xbe", 6) || lk_be16(first + 6) != 2 ||
        lk_be64(first + 256) != offset || size < 16384 || size > LK_MAX_JSON ||
        size % 4096 || (offset && size != offset))
        return LK_INVALID;
    lk_text(name, first + 72, 32);
    id = lk_hash_id(name);
    if (!id)
        return LK_UNSUPPORTED;

    h = malloc((size_t)size + 1);
    if (!h)
        return LK_MEMORY;
    if (!read(context, offset, h, (size_t)size) && !memcmp(h, first, 448 + 64)) {
        memset(h + 448, 0, 64);
        if (!lk_hash(id, h, (size_t)size, NULL, 0, hash) &&
            !memcmp(hash, first + 448, lk_hash_size(id))) {
            h[size] = 0;
            v->version = 2;
            lk_text(v->label, h + 24, 48);
            lk_text(v->uuid, h + 168, 40);
            rc = lk_parse_json((const char *)h + 4096, v, 0);
        }
    }
    free(h);
    return rc;
}

int
lk_open_header(lk_read read, void *context, struct lk_volume *v)
{
    unsigned char       first[LK_FIRST_SIZE];
    unsigned long long  offset;
    int                 rc = LK_INVALID;

    memset(v, 0, sizeof(*v));
    if (read(context, 0, first, sizeof(first)))
        return LK_INVALID;
    if (!memcmp(first, "LUKS\xba\xbe", 6)) {
        if (lk_be16(first + 6) == 1)
            return lk_open_header1(first, v);
        if (lk_be16(first + 6) != 2)
            return LK_UNSUPPORTED;
        rc = lk_open_header2(read, context, first, 0, v);
    }

    /* the place of the second header depends on the size of the first, that isn't known
       if it is damaged */
    for (offset = 0x4000; rc == LK_INVALID && offset <= LK_MAX_JSON; offset *= 2) {
        if (read(context, offset, first, sizeof(first)))
            break;
        if (memcmp(first, "SKUL\xba\xbe", 6))
            continue;
        memset(v, 0, sizeof(*v));
        rc = lk_open_header2(read, context, first, offset, v);
    }
    return rc;
}

/* key slots *****************************************************************/

/* the key was split in stripes, all of them are needed */
static int
lk_merge(int hash, const unsigned char *in, unsigned int size, unsigned int stripes,
         unsigned char *out)
{
    unsigned char   block[LK_MAX_KEY], digest[64], number[4];
    unsigned int    step = lk_hash_size(hash), i, j, k;
    int             rc = 0;

    memset(block, 0, sizeof(block));
    for (i = 0; i < stripes; i++) {
        for (j = 0; j < size; j++)
            block[j] ^= in[i * size + j];
        if (i == stripes - 1)
            break;
        for (j = 0, k = 0; j < size && !rc; j += step, k++) {
            unsigned int part = size - j < step ? size - j : step;

            number[0] = number[1] = number[2] = 0;
            number[3] = (unsigned char)k;
            rc = lk_hash(hash, number, 4, block + j, part, digest);
            memcpy(block + j, digest, part);
        }
    }
    memcpy(out, block, size);
    lk_wipe(block, sizeof(block));
    lk_wipe(digest, sizeof(digest));
    return rc;
}

static int
lk_open_slot(lk_read read, void *context, const struct lk_volume *v, const struct lk_slot *s,
             const char *pass, size_t pass_size, unsigned char *key)
{
    unsigned char   derived[LK_MAX_KEY], digest[LK_MAX_DIGEST], diff = 0;
    unsigned char  *area;
    size_t          used = (size_t)s->key_size * s->stripes, size = (used + 511) / 512 * 512;
    unsigned int    i;
    int             rc;

    area = malloc(size);
    if (!area)
        return LK_MEMORY;
    if (read(context, s->offset, area, size)) {
        free(area);
        return LK_INVALID;
    }

    if (s->kdf == LK_PBKDF2)
        rc = lk_pbkdf2(s->kdf_hash, pass, pass_size, s->salt, s->salt_size, s->time,
                       derived, s->area_key_size) ? LK_MEMORY : LK_OK;
    else {
        rc = (s->kdf == LK_ARGON2ID ? argon2id_hash_raw : argon2i_hash_raw)
             (s->time, s->memory, s->lanes, pass, pass_size, s->salt, s->salt_size,
              derived, s->area_key_size);
        rc = rc == ARGON2_OK ? LK_OK :
             rc == ARGON2_MEMORY_ALLOCATION_ERROR ? LK_MEMORY : LK_INVALID;
    }
    if (!rc)
        rc = lk_decrypt(derived, s->area_key_size, 0, 512, area, size);
    if (!rc && (lk_merge(s->af_hash, area, s->key_size, s->stripes, key) ||
                lk_pbkdf2(v->digest_hash, (const char *)key, v->key_size, v->digest_salt,
                          v->digest_salt_size, v->digest_iterations, digest, v->digest_size)))
        rc = LK_MEMORY;
    if (!rc) {
        for (i = 0; i < v->digest_size; i++)
            diff |= digest[i] ^ v->digest[i];
        if (diff)
            rc = LK_WRONG;
    }

    if (rc)
        lk_wipe(key, v->key_size);
    lk_wipe(derived, sizeof(derived));
    lk_wipe(area, size);
    free(area);
    return rc;
}

int
lk_open(lk_read read, void *context, const struct lk_volume *v,
        const char *pass, size_t pass_size, unsigned char *key)
{
    unsigned int    i;
    int             rc, result = v->slots ? LK_WRONG : LK_UNSUPPORTED;

    for (i = 0; i < v->slots; i++) {
        rc = lk_open_slot(read, context, v, &v->slot[i], pass, pass_size, key);
        if (rc == LK_OK)
            return LK_OK;
        if (rc != LK_WRONG)
            result = rc;        /* the passphrase may be the one of this slot */
    }
    return result;
}
