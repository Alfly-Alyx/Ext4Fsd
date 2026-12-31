/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             fscrypt.c
 * PURPOSE:          Encrypted directories of Linux (fscrypt): calculations.
 *                   Nothing here depends on Windows, AES and SHA-512 are given
 *                   by the caller.
 */

/* INCLUDES *****************************************************************/

#include <string.h>
#include "fscrypt.h"

/* GLOBALS ***************************************************************/

/* first byte of what is mixed with the master key, tells what the result is for */
#define HKDF_CONTEXT_KEY_IDENTIFIER     1
#define HKDF_CONTEXT_PER_FILE_KEY       2

/* DEFINITIONS *************************************************************/

/* clear a key, the compiler can't remove it */
static void
fscrypt_wipe(void *data, unsigned int size)
{
    volatile unsigned char *p = data;

    while (size--)
        *p++ = 0;
}

/* HKDF-SHA512 without salt, for at most one block of output */
static int
fscrypt_hkdf(const unsigned char *master, unsigned int master_size,
             unsigned char context, const unsigned char *info, unsigned int info_size,
             unsigned char *out, unsigned int out_size)
{
    static const unsigned char salt[SHA512_SIZE] = { 0 };
    unsigned char   prk[SHA512_SIZE], block[SHA512_SIZE];
    unsigned char   msg[8 + 1 + FSCRYPT_NONCE_SIZE + 1];
    int             rc = FSCRYPT_INVALID;

    if (info_size > FSCRYPT_NONCE_SIZE || out_size > SHA512_SIZE)
        return rc;

    memcpy(msg, "fscrypt", 8);
    msg[8] = context;
    if (info_size)
        memcpy(msg + 9, info, info_size);
    msg[9 + info_size] = 1;

    if (!fscrypt_hmac_sha512(salt, sizeof(salt), master, master_size, prk) &&
        !fscrypt_hmac_sha512(prk, sizeof(prk), msg, 10 + info_size, block)) {
        memcpy(out, block, out_size);
        rc = FSCRYPT_OK;
    }

    fscrypt_wipe(prk, sizeof(prk));
    fscrypt_wipe(block, sizeof(block));
    return rc;
}

/* read the extended attribute that every encrypted inode has */
int
fscrypt_parse_context(const unsigned char *context, unsigned int size,
                      struct fscrypt_policy *policy)
{
    unsigned int id_size;

    memset(policy, 0, sizeof(*policy));

    if (size == 4 + FSCRYPT_DESCRIPTOR_SIZE + FSCRYPT_NONCE_SIZE && context[0] == 1) {
        policy->version = 1;
        id_size = FSCRYPT_DESCRIPTOR_SIZE;
        context += 4;
    } else if (size == 8 + FSCRYPT_IDENTIFIER_SIZE + FSCRYPT_NONCE_SIZE && context[0] == 2) {
        policy->version = 2;
        id_size = FSCRYPT_IDENTIFIER_SIZE;
        /* data encrypted in units that are not the block of the volume */
        if (context[4])
            return FSCRYPT_UNSUPPORTED;
        context += 8;
    } else {
        return FSCRYPT_INVALID;
    }

    memcpy(policy->key_id, context, id_size);
    memcpy(policy->nonce, context + id_size, FSCRYPT_NONCE_SIZE);
    context -= (policy->version == 1) ? 4 : 8;

    /* the other flags change how the keys or the tweaks are made */
    if (context[1] != FSCRYPT_MODE_AES_256_XTS ||
        context[2] != FSCRYPT_MODE_AES_256_CTS ||
        (context[3] & ~FSCRYPT_POLICY_PAD_MASK))
        return FSCRYPT_UNSUPPORTED;

    policy->padding = 4 << (context[3] & FSCRYPT_POLICY_PAD_MASK);
    return FSCRYPT_OK;
}

/* how the policies of version 1 name a key. It is only a convention of the tools
   (e4crypt, fscrypt), Linux doesn't verify it */
int
fscrypt_key_descriptor(const unsigned char *master, unsigned int size,
                       unsigned char *descriptor)
{
    unsigned char hash[SHA512_SIZE];
    int           rc = FSCRYPT_INVALID;

    if (!fscrypt_sha512(master, size, hash) &&
        !fscrypt_sha512(hash, sizeof(hash), hash)) {
        memcpy(descriptor, hash, FSCRYPT_DESCRIPTOR_SIZE);
        rc = FSCRYPT_OK;
    }
    fscrypt_wipe(hash, sizeof(hash));
    return rc;
}

/* how the policies of version 2 name a key */
int
fscrypt_key_identifier(const unsigned char *master, unsigned int size,
                       unsigned char *identifier)
{
    return fscrypt_hkdf(master, size, HKDF_CONTEXT_KEY_IDENTIFIER, NULL, 0,
                        identifier, FSCRYPT_IDENTIFIER_SIZE);
}

/* the key of one file, directory or link */
int
fscrypt_derive_key(const struct fscrypt_policy *policy,
                   const unsigned char *master, unsigned int master_size,
                   unsigned char *key, unsigned int key_size)
{
    if (key_size > FSCRYPT_MAX_KEY_SIZE)
        return FSCRYPT_INVALID;

    if (policy->version == 2)
        return fscrypt_hkdf(master, master_size, HKDF_CONTEXT_PER_FILE_KEY,
                            policy->nonce, FSCRYPT_NONCE_SIZE, key, key_size);

    if (master_size < key_size)
        return FSCRYPT_INVALID;
    memcpy(key, master, key_size);
    if (fscrypt_aes128_encrypt(policy->nonce, key, key_size)) {
        fscrypt_wipe(key, key_size);
        return FSCRYPT_INVALID;
    }
    return FSCRYPT_OK;
}

/* xor the data with the tweaks of XTS, size is a multiple of 16 */
static void
fscrypt_xts_xor(const unsigned char *first, unsigned char *data, unsigned int size)
{
    unsigned __int64    t[2], d[2], carry;

    memcpy(t, first, sizeof(t));
    for (; size >= FSCRYPT_BLOCK; size -= FSCRYPT_BLOCK, data += FSCRYPT_BLOCK) {
        memcpy(d, data, sizeof(d));
        d[0] ^= t[0];
        d[1] ^= t[1];
        memcpy(data, d, sizeof(d));
        /* next tweak: multiply by x, little endian */
        carry = t[1] >> 63;
        t[1] = (t[1] << 1) | (t[0] >> 63);
        t[0] = (t[0] << 1) ^ (carry ? 0x87 : 0);
    }
}

/* AES-256-XTS of one block of the volume, block is its number in the file */
static int
fscrypt_xts(void *data_key, void *tweak_key, unsigned __int64 block,
            unsigned char *data, unsigned int size, int encrypt)
{
    unsigned char   tweak[FSCRYPT_BLOCK] = { 0 };
    int             i;

    if (!size || size % FSCRYPT_BLOCK)
        return FSCRYPT_INVALID;

    for (i = 0; i < 8; i++)
        tweak[i] = (unsigned char)(block >> (8 * i));
    if (fscrypt_aes_ecb(tweak_key, tweak, sizeof(tweak), 1))
        return FSCRYPT_INVALID;

    fscrypt_xts_xor(tweak, data, size);
    if (fscrypt_aes_ecb(data_key, data, size, encrypt))
        return FSCRYPT_INVALID;
    fscrypt_xts_xor(tweak, data, size);
    return FSCRYPT_OK;
}

int
fscrypt_decrypt_block(void *data_key, void *tweak_key, unsigned __int64 block,
                      unsigned char *data, unsigned int size)
{
    return fscrypt_xts(data_key, tweak_key, block, data, size, 0);
}

int
fscrypt_encrypt_block(void *data_key, void *tweak_key, unsigned __int64 block,
                      unsigned char *data, unsigned int size)
{
    return fscrypt_xts(data_key, tweak_key, block, data, size, 1);
}

/* size on the disk of a name or of the target of a link, max is the largest one */
unsigned int
fscrypt_padded_size(unsigned int size, unsigned int padding, unsigned int max)
{
    if (size < FSCRYPT_BLOCK)
        size = FSCRYPT_BLOCK;
    size = (size + padding - 1) / padding * padding;
    return size > max ? max : size;
}

unsigned int
fscrypt_name_size(unsigned int size, unsigned int padding)
{
    return fscrypt_padded_size(size, padding, FSCRYPT_NAME_MAX);
}

/*
 * AES-256-CBC-CTS (the two last blocks always swapped) with an IV of zeros, for
 * the names and the targets of links. The zeros added at the end are removed from
 * out_size. out has room for size bytes and isn't in.
 */
int
fscrypt_decrypt_name(void *name_key, const unsigned char *in, unsigned int size,
                     unsigned char *out, unsigned int *out_size)
{
    unsigned char   last[FSCRYPT_BLOCK];
    unsigned int    full, tail, i;

    *out_size = 0;
    if (size < FSCRYPT_BLOCK)
        return FSCRYPT_INVALID;

    /* full: position of the block before the last one, tail: size of the last one */
    tail = (size - 1) % FSCRYPT_BLOCK + 1;
    full = size - tail;

    if (full == 0) {
        memcpy(out, in, FSCRYPT_BLOCK);
        if (fscrypt_aes_ecb(name_key, out, FSCRYPT_BLOCK, 0))
            return FSCRYPT_INVALID;
    } else {
        full -= FSCRYPT_BLOCK;
        memcpy(last, in + full, FSCRYPT_BLOCK);
        if (fscrypt_aes_ecb(name_key, last, FSCRYPT_BLOCK, 0))
            return FSCRYPT_INVALID;

        /* the ciphertext in its normal order, except its last block */
        memcpy(out, in, full);
        memcpy(out + full, in + full + FSCRYPT_BLOCK, tail);
        memcpy(out + full + tail, last + tail, FSCRYPT_BLOCK - tail);
        if (fscrypt_aes_ecb(name_key, out, full + FSCRYPT_BLOCK, 0))
            return FSCRYPT_INVALID;

        for (i = FSCRYPT_BLOCK; i < full + FSCRYPT_BLOCK; i++)
            out[i] ^= in[i - FSCRYPT_BLOCK];
        for (i = 0; i < tail; i++)
            out[full + FSCRYPT_BLOCK + i] = last[i] ^ in[full + FSCRYPT_BLOCK + i];
    }

    for (i = 0; i < size && out[i]; i++)
        ;
    *out_size = i;
    return i ? FSCRYPT_OK : FSCRYPT_INVALID;
}

/*
 * The opposite of fscrypt_decrypt_name: out_size is the size on the disk, zeros
 * are added to the name. out has room for out_size bytes and isn't in.
 */
int
fscrypt_encrypt_name(void *name_key, const unsigned char *in, unsigned int size,
                     unsigned char *out, unsigned int out_size)
{
    unsigned char   block[FSCRYPT_BLOCK] = { 0 };
    unsigned int    pos, i, tail;

    if (!size || size > out_size || out_size < FSCRYPT_BLOCK)
        return FSCRYPT_INVALID;

    tail = (out_size - 1) % FSCRYPT_BLOCK + 1;
    for (pos = 0; pos < out_size; pos += FSCRYPT_BLOCK) {

        /* block has the ciphertext of the one before */
        if (pos && pos + tail == out_size)
            memcpy(out + pos, block, tail);
        else if (pos)
            memcpy(out + pos - FSCRYPT_BLOCK, block, FSCRYPT_BLOCK);

        for (i = 0; i < FSCRYPT_BLOCK && pos + i < size; i++)
            block[i] ^= in[pos + i];
        if (fscrypt_aes_ecb(name_key, block, FSCRYPT_BLOCK, 1))
            return FSCRYPT_INVALID;
    }

    /* the last block is before the one that was cut */
    pos -= FSCRYPT_BLOCK;
    memcpy(out + (pos ? pos - FSCRYPT_BLOCK : 0), block, FSCRYPT_BLOCK);
    return FSCRYPT_OK;
}
