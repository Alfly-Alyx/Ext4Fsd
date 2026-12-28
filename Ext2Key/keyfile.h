/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             keyfile.h
 * PURPOSE:          Master key of an encrypted directory, from a passphrase and the
 *                   files that the fscrypt tool of Linux keeps in the volume:
 *                   .fscrypt/policies/<policy> and .fscrypt/protectors/<protector>
 */

#ifndef _KEYFILE_HEADER_
#define _KEYFILE_HEADER_

#include <stddef.h>

#define KF_WRAPPING_KEY     32      /* key made with a passphrase, and of a protector */
#define KF_MAX_KEY          64
#define KF_MAX_ID           32      /* hexadecimal digits of a policy or a protector */
#define KF_MAX_PROTECTORS   16      /* that can open one policy */

#define KF_OK               0
#define KF_INVALID          (-1)    /* damaged, or unknown */
#define KF_WRONG            (-2)    /* not the right passphrase */
#define KF_MEMORY           (-3)

/* source of a protector */
#define KF_SOURCE_LOGIN     1       /* the passphrase of a Linux account */
#define KF_SOURCE_CUSTOM    2       /* a passphrase */
#define KF_SOURCE_RAW       3       /* a file of 32 bytes */

struct kf_wrapped {
    unsigned char   iv[16];
    unsigned char   data[KF_MAX_KEY];
    unsigned char   hmac[32];
    unsigned int    size;           /* of data */
};

struct kf_protector {
    char                id[KF_MAX_ID + 1];
    int                 source;
    char                name[64];   /* UTF-8, given by the user */
    unsigned int        time, memory, parallelism;
    unsigned char       salt[64];
    unsigned int        salt_size;
    struct kf_wrapped   key;
};

struct kf_policy {
    char                id[KF_MAX_ID + 1];
    unsigned int        count;
    struct {
        char                id[KF_MAX_ID + 1];
        struct kf_wrapped   key;
    } protector[KF_MAX_PROTECTORS];
};

/* given by the caller, return 0 on success */
int kf_hmac_sha256(const unsigned char *key, size_t key_size,
                   const unsigned char *a, size_t a_size,
                   const unsigned char *b, size_t b_size, unsigned char *mac);
int kf_aes256_encrypt(const unsigned char *key, unsigned char *data, size_t size); /* ECB */

int kf_parse_policy(const unsigned char *file, size_t size, struct kf_policy *policy);
int kf_parse_protector(const unsigned char *file, size_t size, struct kf_protector *protector);

/* the key of a protector: secret is the passphrase, UTF-8 without the final zero, or
   the 32 bytes of KF_SOURCE_RAW. KF_WRONG if it isn't the right one */
int kf_open_protector(const struct kf_protector *protector,
                      const unsigned char *secret, size_t size, unsigned char *key);

/* the master key, with the key of the protector number index of the policy */
int kf_open_policy(const struct kf_policy *policy, unsigned int index,
                   const unsigned char *protector_key,
                   unsigned char *master, unsigned int *master_size);

void kf_wipe(void *data, size_t size);

#endif /* _KEYFILE_HEADER_ */
