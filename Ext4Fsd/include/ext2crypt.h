/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             ext2crypt.h
 * PURPOSE:          AES keys of Windows (cng.sys), for crypt.c and luks.c
 */

#ifndef _EXT2_CRYPT_HEADER_
#define _EXT2_CRYPT_HEADER_

#include <bcrypt.h>
#include "fscrypt.h"

/* an AES key ready to be used by fscrypt_aes_ecb, at any IRQL up to APC_LEVEL */
typedef struct _EXT2_AES_KEY {
    BCRYPT_KEY_HANDLE   Handle;
    PUCHAR              Object;
    FAST_MUTEX          Lock;
} EXT2_AES_KEY, *PEXT2_AES_KEY;

/* before the first key, at PASSIVE_LEVEL */
NTSTATUS
Ext2CryptOpen(VOID);

NTSTATUS
Ext2CryptInitAes(PEXT2_AES_KEY Aes, PUCHAR Key, ULONG Size);

VOID
Ext2CryptFreeAes(PEXT2_AES_KEY Aes);

#endif /* _EXT2_CRYPT_HEADER_ */
