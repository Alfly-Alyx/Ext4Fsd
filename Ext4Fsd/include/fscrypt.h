/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             fscrypt.h
 * PURPOSE:          Encrypted directories of Linux (fscrypt): format on the disk
 *                   and calculations, as described in the Linux documentation
 *                   Documentation/filesystems/fscrypt.rst
 */

#ifndef _FSCRYPT_HEADER_
#define _FSCRYPT_HEADER_

/* name of the extended attribute with the context of an inode
   (index EXT4_XATTR_INDEX_ENCRYPTION) */
#define FSCRYPT_XATTR_NAME          "c"

#define FSCRYPT_MODE_AES_256_XTS    1       /* data */
#define FSCRYPT_MODE_AES_256_CTS    4       /* names and link targets */

#define FSCRYPT_POLICY_PAD_MASK     0x03    /* names padded to 4, 8, 16 or 32 */

#define FSCRYPT_NONCE_SIZE          16
#define FSCRYPT_DESCRIPTOR_SIZE     8       /* names the master key, version 1 */
#define FSCRYPT_IDENTIFIER_SIZE     16      /* names the master key, version 2 */
#define FSCRYPT_MIN_KEY_SIZE        32      /* for AES-256 */
#define FSCRYPT_MAX_KEY_SIZE        64
#define FSCRYPT_XTS_KEY_SIZE        64
#define FSCRYPT_CTS_KEY_SIZE        32
#define FSCRYPT_BLOCK               16      /* block of AES */
#define FSCRYPT_NAME_MAX            255
#define SHA512_SIZE                 64

#define FSCRYPT_OK                  0
#define FSCRYPT_INVALID             (-1)    /* damaged, or not enough memory */
#define FSCRYPT_UNSUPPORTED         (-2)    /* mode or flag that isn't implemented */

/* what the context of an inode says */
struct fscrypt_policy {
    int             version;                            /* 1 or 2 */
    unsigned int    padding;                            /* of the names */
    unsigned char   key_id[FSCRYPT_IDENTIFIER_SIZE];    /* descriptor or identifier */
    unsigned char   nonce[FSCRYPT_NONCE_SIZE];
};

/*
 * Given by the caller of these functions: return 0 on success. The buffers of
 * fscrypt_aes_ecb are encrypted or decrypted in place, size is a multiple of 16.
 */
int fscrypt_aes_ecb(void *aes, unsigned char *data, unsigned int size, int encrypt);
int fscrypt_aes128_encrypt(const unsigned char *key, unsigned char *data, unsigned int size);
int fscrypt_sha512(const unsigned char *data, unsigned int size, unsigned char *hash);
int fscrypt_hmac_sha512(const unsigned char *key, unsigned int key_size,
                        const unsigned char *data, unsigned int size, unsigned char *hash);

int fscrypt_parse_context(const unsigned char *context, unsigned int size,
                          struct fscrypt_policy *policy);
int fscrypt_key_descriptor(const unsigned char *master, unsigned int size,
                           unsigned char *descriptor);
int fscrypt_key_identifier(const unsigned char *master, unsigned int size,
                           unsigned char *identifier);
int fscrypt_derive_key(const struct fscrypt_policy *policy,
                       const unsigned char *master, unsigned int master_size,
                       unsigned char *key, unsigned int key_size);

int fscrypt_decrypt_block(void *data_key, void *tweak_key, unsigned __int64 block,
                          unsigned char *data, unsigned int size);
int fscrypt_decrypt_name(void *name_key, const unsigned char *in, unsigned int size,
                         unsigned char *out, unsigned int *out_size);
int fscrypt_encrypt_block(void *data_key, void *tweak_key, unsigned __int64 block,
                          unsigned char *data, unsigned int size);
int fscrypt_encrypt_name(void *name_key, const unsigned char *in, unsigned int size,
                         unsigned char *out, unsigned int out_size);
unsigned int fscrypt_padded_size(unsigned int size, unsigned int padding, unsigned int max);
unsigned int fscrypt_name_size(unsigned int size, unsigned int padding);

#endif /* _FSCRYPT_HEADER_ */
