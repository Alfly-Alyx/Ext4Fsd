/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luks.h
 * PURPOSE:          Volume key of a LUKS volume (version 1 or 2), from its header and a
 *                   passphrase. Only AES-XTS, nothing is ever written.
 */

#ifndef _LUKS_HEADER_
#define _LUKS_HEADER_

#include <stddef.h>

#define LK_OK               0
#define LK_INVALID          (-1)    /* not LUKS, or damaged */
#define LK_WRONG            (-2)    /* no key slot has this passphrase */
#define LK_MEMORY           (-3)
#define LK_UNSUPPORTED      (-4)    /* another cipher, being encrypted again... */

#define LK_MAX_KEY          64
#define LK_MAX_DIGEST       64
#define LK_MAX_SALT         64
#define LK_MAX_SLOTS        32
#define LK_FIRST_SIZE       4096    /* what lk_header_size needs */
#define LK_MAX_AREAS        (16 * 1024 * 1024)

enum { LK_SHA1 = 1, LK_SHA256, LK_SHA512 };             /* hash */
enum { LK_PBKDF2 = 1, LK_ARGON2I, LK_ARGON2ID };        /* kdf */

struct lk_slot {
    int                 kdf, kdf_hash, af_hash;
    unsigned int        time, memory, lanes;    /* time: iterations of PBKDF2 */
    unsigned int        stripes, key_size, area_key_size;
    unsigned long long  offset;                 /* of the area, in bytes */
    unsigned char       salt[LK_MAX_SALT];
    unsigned int        salt_size;
};

struct lk_volume {
    int                 version;
    char                uuid[41], label[49];
    unsigned long long  offset, size;           /* of the data, in bytes, size 0: to the end */
    unsigned long long  tweak;                  /* of the first sector, in units of 512 bytes */
    unsigned int        sector_size, key_size;
    int                 discard;                /* TRIM is allowed */
    int                 digest_hash;
    unsigned int        digest_iterations, digest_size, digest_salt_size;
    unsigned char       digest[LK_MAX_DIGEST], digest_salt[LK_MAX_SALT];
    unsigned int        slots, skipped;         /* usable, and of an unknown kind */
    struct lk_slot      slot[LK_MAX_SLOTS];
};

/* given by the caller, return 0 on success */
int lk_hash(int hash, const unsigned char *a, size_t a_size,
            const unsigned char *b, size_t b_size, unsigned char *out);
int lk_pbkdf2(int hash, const char *pass, size_t pass_size, const unsigned char *salt,
              size_t salt_size, unsigned int iterations, unsigned char *out, size_t size);
/* ECB, key_size 16 or 32 */
int lk_aes(const unsigned char *key, size_t key_size, unsigned char *data, size_t size,
           int encrypt);
/* bytes of the header, returns 0 on success */
typedef int (*lk_read)(void *context, unsigned long long offset, void *data, size_t size);

/* the header, copied and checked: the second one of LUKS2 is used if the first is damaged */
int lk_open_header(lk_read read, void *context, struct lk_volume *volume);

/* the key of the volume, volume->key_size bytes */
int lk_open(lk_read read, void *context, const struct lk_volume *volume,
            const char *pass, size_t pass_size, unsigned char *key);

/* data of consecutive sectors, tweak is the one of the first in units of 512 bytes */
int lk_decrypt(const unsigned char *key, size_t key_size, unsigned long long tweak,
               unsigned int sector_size, unsigned char *data, size_t size);

#endif /* _LUKS_HEADER_ */
