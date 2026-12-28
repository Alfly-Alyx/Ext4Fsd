/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             keyfile.c
 * PURPOSE:          Master key of an encrypted directory, see keyfile.h. Nothing
 *                   here depends on Windows. The files come from the volume, they
 *                   can contain anything.
 */

#include <string.h>
#include "keyfile.h"
#include "argon2/argon2.h"

/* limits of what a damaged file can ask for, fscrypt uses at most 128 MB */
#define KF_MAX_MEMORY       (1024 * 1024)   /* KB */
#define KF_MAX_TIME         1000

void
kf_wipe(void *data, size_t size)
{
    volatile unsigned char *p = data;

    while (size--)
        *p++ = 0;
}

/* the files are protocol buffers: fields with a number and a type */
struct kf_field {
    unsigned int            number;
    int                     bytes;          /* 1: data and size, 0: value */
    unsigned long long      value;
    const unsigned char    *data;
    size_t                  size;
};

static int
kf_varint(const unsigned char **p, const unsigned char *end, unsigned long long *value)
{
    int shift;

    *value = 0;
    for (shift = 0; shift < 64 && *p < end; shift += 7) {
        unsigned char c = *(*p)++;
        *value |= (unsigned long long)(c & 0x7f) << shift;
        if (!(c & 0x80))
            return 1;
    }
    return 0;
}

/* 1: a field, 0: the end, KF_INVALID */
static int
kf_next(const unsigned char **p, const unsigned char *end, struct kf_field *f)
{
    unsigned long long n;

    if (*p == end)
        return 0;
    if (!kf_varint(p, end, &n) || !(n >> 3) || (n >> 3) > 0x1fffffff)
        return KF_INVALID;
    f->number = (unsigned int)(n >> 3);
    f->bytes = 0;
    f->value = 0;
    f->data = NULL;
    f->size = 0;

    switch (n & 7) {
    case 0:
        return kf_varint(p, end, &f->value) ? 1 : KF_INVALID;
    case 1:
    case 5:
        n = (n & 7) == 1 ? 8 : 4;
        break;
    case 2:
        f->bytes = 1;
        if (!kf_varint(p, end, &n))
            return KF_INVALID;
        break;
    default:
        return KF_INVALID;
    }

    if (n > (unsigned long long)(end - *p))
        return KF_INVALID;
    f->data = *p;
    f->size = (size_t)n;
    *p += f->size;
    return 1;
}

static int
kf_copy(const struct kf_field *f, void *out, size_t size)
{
    if (!f->bytes || f->size != size)
        return KF_INVALID;
    memcpy(out, f->data, size);
    return KF_OK;
}

/* the name of a file: hexadecimal digits, nothing that could be a path */
static int
kf_id(const struct kf_field *f, char *id)
{
    size_t i;

    if (!f->bytes || !f->size || f->size > KF_MAX_ID)
        return KF_INVALID;
    for (i = 0; i < f->size; i++) {
        if (!(f->data[i] >= '0' && f->data[i] <= '9') &&
            !(f->data[i] >= 'a' && f->data[i] <= 'f'))
            return KF_INVALID;
        id[i] = (char)f->data[i];
    }
    id[i] = 0;
    return KF_OK;
}

static int
kf_parse_wrapped(const struct kf_field *in, struct kf_wrapped *w)
{
    const unsigned char    *p = in->data, *end = p + in->size;
    struct kf_field         f;
    int                     rc, have = 0;

    if (!in->bytes)
        return KF_INVALID;
    while ((rc = kf_next(&p, end, &f)) == 1) {
        switch (f.number) {
        case 1:
            rc = kf_copy(&f, w->iv, sizeof(w->iv));
            have |= 1;
            break;
        case 2:
            if (!f.bytes || !f.size || f.size > sizeof(w->data))
                return KF_INVALID;
            memcpy(w->data, f.data, f.size);
            w->size = (unsigned int)f.size;
            have |= 2;
            break;
        case 3:
            rc = kf_copy(&f, w->hmac, sizeof(w->hmac));
            have |= 4;
            break;
        }
        if (rc < 0)
            return rc;
    }
    return (rc < 0 || have != 7) ? KF_INVALID : KF_OK;
}

int
kf_parse_policy(const unsigned char *file, size_t size, struct kf_policy *policy)
{
    const unsigned char    *p = file, *end = file + size, *q;
    struct kf_field         f, g;
    int                     rc, sub, have;

    memset(policy, 0, sizeof(*policy));
    while ((rc = kf_next(&p, end, &f)) == 1) {
        if (f.number == 1) {
            if (kf_id(&f, policy->id))
                return KF_INVALID;
        } else if (f.number == 3 && policy->count < KF_MAX_PROTECTORS) {
            if (!f.bytes)
                return KF_INVALID;
            q = f.data;
            have = 0;
            while ((sub = kf_next(&q, f.data + f.size, &g)) == 1) {
                if (g.number == 1) {
                    if (kf_id(&g, policy->protector[policy->count].id))
                        return KF_INVALID;
                    have |= 1;
                } else if (g.number == 2) {
                    if (kf_parse_wrapped(&g, &policy->protector[policy->count].key))
                        return KF_INVALID;
                    have |= 2;
                }
            }
            if (sub < 0 || have != 3)
                return KF_INVALID;
            policy->count++;
        }
    }
    return (rc < 0 || !policy->id[0] || !policy->count) ? KF_INVALID : KF_OK;
}

int
kf_parse_protector(const unsigned char *file, size_t size, struct kf_protector *protector)
{
    const unsigned char    *p = file, *end = file + size, *q;
    unsigned long long      value[6] = { 0 };
    struct kf_field         f, g;
    int                     rc, sub, have = 0;

    memset(protector, 0, sizeof(*protector));
    while ((rc = kf_next(&p, end, &f)) == 1) {
        switch (f.number) {
        case 1:
            if (kf_id(&f, protector->id))
                return KF_INVALID;
            break;
        case 2:
            protector->source = f.value <= KF_SOURCE_RAW ? (int)f.value : 0;
            break;
        case 3:
            if (f.bytes && f.size < sizeof(protector->name))
                memcpy(protector->name, f.data, f.size);
            break;
        case 4:
            if (!f.bytes)
                return KF_INVALID;
            q = f.data;
            while ((sub = kf_next(&q, f.data + f.size, &g)) == 1) {
                if (!g.bytes && g.number < 6)
                    value[g.number] = g.value;
            }
            if (sub < 0)
                return KF_INVALID;
            break;
        case 5:
            if (!f.bytes || f.size > sizeof(protector->salt))
                return KF_INVALID;
            memcpy(protector->salt, f.data, f.size);
            protector->salt_size = (unsigned int)f.size;
            break;
        case 7:
            if (kf_parse_wrapped(&f, &protector->key))
                return KF_INVALID;
            have = 1;
            break;
        }
    }
    if (rc < 0 || !protector->id[0] || !protector->source || !have ||
        protector->key.size != KF_WRAPPING_KEY)
        return KF_INVALID;

    if (protector->source != KF_SOURCE_RAW) {
        /* old versions of fscrypt only used the low 8 bits, without the flag */
        if (!value[5])
            value[4] &= 0xff;
        if (!value[2] || value[2] > KF_MAX_TIME || !value[4] || value[4] > 255 ||
            value[3] > KF_MAX_MEMORY || protector->salt_size < 8)
            return KF_INVALID;
        protector->time = (unsigned int)value[2];
        protector->memory = (unsigned int)value[3];
        protector->parallelism = (unsigned int)value[4];
    }
    return KF_OK;
}

/* AES-256-CTR and HMAC-SHA256, with two keys made from key by HKDF-SHA256 */
static int
kf_unwrap(const unsigned char *key, const struct kf_wrapped *w, unsigned char *out)
{
    static const unsigned char  salt[32] = { 0 };
    static const unsigned char  one = 1, two = 2;
    unsigned char               prk[32], enc[32], auth[32], mac[32], stream[KF_MAX_KEY];
    unsigned char               counter[16], diff = 0;
    unsigned int                i;
    int                         j, rc = KF_MEMORY;

    if (kf_hmac_sha256(salt, 32, key, KF_WRAPPING_KEY, NULL, 0, prk) ||
        kf_hmac_sha256(prk, 32, &one, 1, NULL, 0, enc) ||
        kf_hmac_sha256(prk, 32, enc, 32, &two, 1, auth) ||
        kf_hmac_sha256(auth, 32, w->iv, sizeof(w->iv), w->data, w->size, mac))
        goto errorout;

    for (i = 0; i < 32; i++)
        diff |= mac[i] ^ w->hmac[i];
    if (diff) {
        rc = KF_WRONG;
        goto errorout;
    }

    memcpy(counter, w->iv, sizeof(counter));
    for (i = 0; i < sizeof(stream); i += 16) {
        memcpy(stream + i, counter, 16);
        for (j = 15; j >= 0 && !++counter[j]; j--)
            ;
    }
    if (kf_aes256_encrypt(enc, stream, sizeof(stream)))
        goto errorout;
    for (i = 0; i < w->size; i++)
        out[i] = w->data[i] ^ stream[i];
    rc = KF_OK;

errorout:
    kf_wipe(prk, sizeof(prk));
    kf_wipe(enc, sizeof(enc));
    kf_wipe(auth, sizeof(auth));
    kf_wipe(stream, sizeof(stream));
    return rc;
}

int
kf_open_protector(const struct kf_protector *protector,
                  const unsigned char *secret, size_t size, unsigned char *key)
{
    unsigned char   hash[KF_WRAPPING_KEY];
    int             rc;

    if (protector->source == KF_SOURCE_RAW) {
        if (size != KF_WRAPPING_KEY)
            return KF_WRONG;
        return kf_unwrap(secret, &protector->key, key);
    }

    /* memory: argon2 wants at least 8 KB for each lane */
    rc = argon2id_hash_raw(protector->time, protector->memory, protector->parallelism,
                           secret, size, protector->salt, protector->salt_size,
                           hash, sizeof(hash));
    if (rc == ARGON2_OK)
        rc = kf_unwrap(hash, &protector->key, key);
    else
        rc = rc == ARGON2_MEMORY_ALLOCATION_ERROR ? KF_MEMORY : KF_INVALID;
    kf_wipe(hash, sizeof(hash));
    return rc;
}

int
kf_open_policy(const struct kf_policy *policy, unsigned int index,
               const unsigned char *protector_key,
               unsigned char *master, unsigned int *master_size)
{
    if (index >= policy->count)
        return KF_INVALID;
    *master_size = policy->protector[index].key.size;
    return kf_unwrap(protector_key, &policy->protector[index].key, master);
}
