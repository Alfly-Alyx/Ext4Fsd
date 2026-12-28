/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             crypt.c
 * PURPOSE:          Encrypted directories of Linux (fscrypt).
 *                   The keys are only kept in nonpaged memory, they are never
 *                   written on a disk, in the registry or in the debug output.
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"
#include <linux/ext4_xattr.h>
#include <bcrypt.h>
#include "fscrypt.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* limit of what is kept in nonpaged memory for one volume */
#define EXT2_MAX_MASTER_KEYS        64

/* read or written at once */
#define EXT2_CRYPT_CHUNK            (64 * 1024)

#define EXT2_CRYPT_MAGIC            'RC2E'

/* more than the size of the extended attribute of an encrypted inode */
#define EXT2_CRYPT_CONTEXT          64

/* a key given by the user, linked to Vcb->CryptKeys */
typedef struct _EXT2_MASTER_KEY {
    LIST_ENTRY          Link;
    UCHAR               Descriptor[FSCRYPT_DESCRIPTOR_SIZE];
    UCHAR               Identifier[FSCRYPT_IDENTIFIER_SIZE];
    ULONG               Size;
    UCHAR               Key[FSCRYPT_MAX_KEY_SIZE];
} EXT2_MASTER_KEY, *PEXT2_MASTER_KEY;

/* an AES key ready to be used, at any IRQL up to APC_LEVEL */
typedef struct _EXT2_AES_KEY {
    BCRYPT_KEY_HANDLE   Handle;
    PUCHAR              Object;
    FAST_MUTEX          Lock;
} EXT2_AES_KEY, *PEXT2_AES_KEY;

/* what is needed to use an encrypted inode, Mcb->Crypt */
struct _EXT2_CRYPT_INFO {
    struct fscrypt_policy   Policy;
    EXT2_AES_KEY            Data;       /* data of a file, or names */
    EXT2_AES_KEY            Tweak;      /* only for the data of a file */
    KEVENT                  Writer;     /* signaled if nobody writes the data */
};

static BCRYPT_ALG_HANDLE    Ext2CryptAes;
static BCRYPT_ALG_HANDLE    Ext2CryptSha;
static BCRYPT_ALG_HANDLE    Ext2CryptHmac;
static ULONG                Ext2CryptAesObject;
static BOOLEAN              Ext2CryptReady;

/* DEFINITIONS *************************************************************/

/* AES and SHA-512 are the ones of Windows (cng.sys) */

static VOID
Ext2CryptClose(VOID)
{
    Ext2CryptReady = FALSE;
    if (Ext2CryptAes)
        BCryptCloseAlgorithmProvider(Ext2CryptAes, 0);
    if (Ext2CryptSha)
        BCryptCloseAlgorithmProvider(Ext2CryptSha, 0);
    if (Ext2CryptHmac)
        BCryptCloseAlgorithmProvider(Ext2CryptHmac, 0);
    Ext2CryptAes = Ext2CryptSha = Ext2CryptHmac = NULL;
}

/* called when the first key is given, not at the start of the driver */
static NTSTATUS
Ext2CryptOpen(VOID)
{
    NTSTATUS    Status = STATUS_SUCCESS;
    ULONG       Done;

    ExAcquireResourceExclusiveLite(&Ext2Global->Resource, TRUE);

    if (!Ext2CryptReady) {

        /* paging reads are at APC_LEVEL */
        Status = BCryptOpenAlgorithmProvider(&Ext2CryptAes, BCRYPT_AES_ALGORITHM,
                                             NULL, BCRYPT_PROV_DISPATCH);
        if (NT_SUCCESS(Status))
            Status = BCryptSetProperty(Ext2CryptAes, BCRYPT_CHAINING_MODE,
                                       (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                                       sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
        if (NT_SUCCESS(Status))
            Status = BCryptGetProperty(Ext2CryptAes, BCRYPT_OBJECT_LENGTH,
                                       (PUCHAR)&Ext2CryptAesObject,
                                       sizeof(ULONG), &Done, 0);
        if (NT_SUCCESS(Status))
            Status = BCryptOpenAlgorithmProvider(&Ext2CryptSha, BCRYPT_SHA512_ALGORITHM,
                                                 NULL, 0);
        if (NT_SUCCESS(Status))
            Status = BCryptOpenAlgorithmProvider(&Ext2CryptHmac, BCRYPT_SHA512_ALGORITHM,
                                                 NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
        if (NT_SUCCESS(Status))
            Ext2CryptReady = TRUE;
        else
            Ext2CryptClose();
    }

    ExReleaseResourceLite(&Ext2Global->Resource);

    return Status;
}

static VOID
Ext2CryptFreeAes(PEXT2_AES_KEY Aes)
{
    if (Aes->Handle) {
        BCryptDestroyKey(Aes->Handle);
        Aes->Handle = NULL;
    }
    if (Aes->Object) {
        RtlSecureZeroMemory(Aes->Object, Ext2CryptAesObject);
        Ext2FreePool(Aes->Object, EXT2_CRYPT_MAGIC);
        Aes->Object = NULL;
    }
}

static NTSTATUS
Ext2CryptInitAes(PEXT2_AES_KEY Aes, PUCHAR Key, ULONG Size)
{
    NTSTATUS Status;

    ExInitializeFastMutex(&Aes->Lock);
    Aes->Handle = NULL;
    Aes->Object = Ext2AllocatePool(NonPagedPool, Ext2CryptAesObject, EXT2_CRYPT_MAGIC);
    if (!Aes->Object)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = BCryptGenerateSymmetricKey(Ext2CryptAes, &Aes->Handle, Aes->Object,
                                        Ext2CryptAesObject, Key, Size, 0);
    if (!NT_SUCCESS(Status)) {
        Aes->Handle = NULL;
        Ext2CryptFreeAes(Aes);
    }
    return Status;
}

int
fscrypt_aes_ecb(void *aes, unsigned char *data, unsigned int size, int encrypt)
{
    PEXT2_AES_KEY   Aes = aes;
    NTSTATUS        Status;
    ULONG           Done = 0;

    /* a key can't be used by two threads at the same time */
    ExAcquireFastMutex(&Aes->Lock);
    if (encrypt)
        Status = BCryptEncrypt(Aes->Handle, data, size, NULL, NULL, 0, data, size, &Done, 0);
    else
        Status = BCryptDecrypt(Aes->Handle, data, size, NULL, NULL, 0, data, size, &Done, 0);
    ExReleaseFastMutex(&Aes->Lock);

    return !NT_SUCCESS(Status) || Done != size;
}

int
fscrypt_aes128_encrypt(const unsigned char *key, unsigned char *data, unsigned int size)
{
    EXT2_AES_KEY    Aes;
    int             rc;

    if (!NT_SUCCESS(Ext2CryptInitAes(&Aes, (PUCHAR)key, 16)))
        return 1;
    rc = fscrypt_aes_ecb(&Aes, data, size, 1);
    Ext2CryptFreeAes(&Aes);
    return rc;
}

static int
Ext2CryptHash(BCRYPT_ALG_HANDLE Algorithm, const UCHAR *Key, ULONG KeySize,
              const UCHAR *Data, ULONG Size, PUCHAR Hash)
{
    BCRYPT_HASH_HANDLE  Handle = NULL;
    NTSTATUS            Status;

    Status = BCryptCreateHash(Algorithm, &Handle, NULL, 0, (PUCHAR)Key, KeySize, 0);
    if (!NT_SUCCESS(Status))
        return 1;
    Status = BCryptHashData(Handle, (PUCHAR)Data, Size, 0);
    if (NT_SUCCESS(Status))
        Status = BCryptFinishHash(Handle, Hash, SHA512_SIZE, 0);
    BCryptDestroyHash(Handle);

    return !NT_SUCCESS(Status);
}

int
fscrypt_sha512(const unsigned char *data, unsigned int size, unsigned char *hash)
{
    return Ext2CryptHash(Ext2CryptSha, NULL, 0, data, size, hash);
}

int
fscrypt_hmac_sha512(const unsigned char *key, unsigned int key_size,
                    const unsigned char *data, unsigned int size, unsigned char *hash)
{
    return Ext2CryptHash(Ext2CryptHmac, key, key_size, data, size, hash);
}

/* the caller has Vcb->CryptLock */
static PEXT2_MASTER_KEY
Ext2CryptFindKey(PEXT2_VCB Vcb, struct fscrypt_policy *Policy)
{
    PEXT2_MASTER_KEY    Key;
    PLIST_ENTRY         Link;

    for (Link = Vcb->CryptKeys.Flink; Link != &Vcb->CryptKeys; Link = Link->Flink) {
        Key = CONTAINING_RECORD(Link, EXT2_MASTER_KEY, Link);
        if (Policy->version == 1) {
            if (!memcmp(Key->Descriptor, Policy->key_id, FSCRYPT_DESCRIPTOR_SIZE))
                return Key;
        } else {
            if (!memcmp(Key->Identifier, Policy->key_id, FSCRYPT_IDENTIFIER_SIZE))
                return Key;
        }
    }

    return NULL;
}

VOID
Ext2CryptInitVcb(PEXT2_VCB Vcb)
{
    ExInitializeResourceLite(&Vcb->CryptLock);
    InitializeListHead(&Vcb->CryptKeys);
}

/* forget the keys given by the user: one of them, or all without Identifier */
ULONG
Ext2CryptForgetKeys(PEXT2_VCB Vcb, PUCHAR Identifier)
{
    PEXT2_MASTER_KEY    Key;
    PLIST_ENTRY         Link, Next;
    ULONG               Count = 0;

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Vcb->CryptLock, TRUE);

    for (Link = Vcb->CryptKeys.Flink; Link != &Vcb->CryptKeys; Link = Next) {
        Next = Link->Flink;
        Key = CONTAINING_RECORD(Link, EXT2_MASTER_KEY, Link);
        if (Identifier && memcmp(Key->Identifier, Identifier, FSCRYPT_IDENTIFIER_SIZE))
            continue;
        RemoveEntryList(Link);
        Vcb->CryptKeyCount--;
        RtlSecureZeroMemory(Key, sizeof(EXT2_MASTER_KEY));
        Ext2FreePool(Key, EXT2_CRYPT_MAGIC);
        Count++;
    }

    ExReleaseResourceLite(&Vcb->CryptLock);
    KeLeaveCriticalRegion();

    return Count;
}

VOID
Ext2CryptDestroyVcb(PEXT2_VCB Vcb)
{
    Ext2CryptForgetKeys(Vcb, NULL);
    ExDeleteResourceLite(&Vcb->CryptLock);
}

VOID
Ext2CryptFreeInfo(PEXT2_CRYPT_INFO Info)
{
    Ext2CryptFreeAes(&Info->Data);
    Ext2CryptFreeAes(&Info->Tweak);
    Ext2FreePool(Info, EXT2_CRYPT_MAGIC);
}

/* the policy and the nonce of an inode, as they are on the disk */
static NTSTATUS
Ext2CryptReadContext(
    IN PEXT2_IRP_CONTEXT        IrpContext,
    IN PEXT2_VCB                Vcb,
    IN PEXT2_MCB                Mcb,
    OUT PUCHAR                  Context,
    OUT size_t                 *Size
)
{
    struct ext4_xattr_ref   Ref;
    int                     rc;

    *Size = 0;
    RtlZeroMemory(&Ref, sizeof(Ref));

    rc = ext4_fs_get_xattr_ref(IrpContext, Vcb, Mcb, &Ref);
    if (rc)
        return Ext2WinntError(rc);
    rc = ext4_fs_get_xattr(&Ref, EXT4_XATTR_INDEX_ENCRYPTION, FSCRYPT_XATTR_NAME,
                           sizeof(FSCRYPT_XATTR_NAME) - 1, Context, EXT2_CRYPT_CONTEXT, Size);
    Ref.dirty = FALSE;
    ext4_fs_put_xattr_ref(&Ref);

    if (rc || *Size > EXT2_CRYPT_CONTEXT)
        return STATUS_FILE_CORRUPT_ERROR;

    return STATUS_SUCCESS;
}

static NTSTATUS
Ext2CryptReadPolicy(
    IN PEXT2_IRP_CONTEXT        IrpContext,
    IN PEXT2_VCB                Vcb,
    IN PEXT2_MCB                Mcb,
    OUT struct fscrypt_policy  *Policy
)
{
    UCHAR       Context[EXT2_CRYPT_CONTEXT];
    size_t      Size;
    NTSTATUS    Status;

    RtlZeroMemory(Policy, sizeof(*Policy));

    Status = Ext2CryptReadContext(IrpContext, Vcb, Mcb, Context, &Size);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (fscrypt_parse_context(Context, (unsigned int)Size, Policy)) {
    case FSCRYPT_OK:
        return STATUS_SUCCESS;
    case FSCRYPT_UNSUPPORTED:
        return STATUS_NOT_SUPPORTED;
    }

    return STATUS_FILE_CORRUPT_ERROR;
}

/*
 * Must succeed before anything encrypted is read: loads the key of the inode if
 * the user gave the master key, otherwise returns STATUS_FILE_ENCRYPTED. Mcb is
 * referenced by the caller, at PASSIVE_LEVEL.
 */
NTSTATUS
Ext2CryptPrepare(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb
)
{
    struct fscrypt_policy   Policy;
    PEXT2_MASTER_KEY        Master;
    PEXT2_CRYPT_INFO        Info = NULL;
    UCHAR                   Key[FSCRYPT_MAX_KEY_SIZE];
    /* a file becomes a link when a reparse point is set, their keys start with
       the same bytes */
    BOOLEAN                 IsFile = !S_ISDIR(Mcb->Inode.i_mode);
    NTSTATUS                Status;

    if (!IsInodeEncrypted(Vcb, &Mcb->Inode))
        return STATUS_SUCCESS;

    if (!Vcb->CryptKeyCount)
        return STATUS_FILE_ENCRYPTED;

    if (Mcb->Crypt) {
        /* the master key could have been removed since */
        ExAcquireResourceSharedLite(&Vcb->CryptLock, TRUE);
        Master = Ext2CryptFindKey(Vcb, &Mcb->Crypt->Policy);
        ExReleaseResourceLite(&Vcb->CryptLock);
        return Master ? STATUS_SUCCESS : STATUS_FILE_ENCRYPTED;
    }

    Status = Ext2CryptReadPolicy(IrpContext, Vcb, Mcb, &Policy);
    if (!NT_SUCCESS(Status) && Status != STATUS_NOT_SUPPORTED)
        return Status;

    ExAcquireResourceSharedLite(&Vcb->CryptLock, TRUE);

    Master = Ext2CryptFindKey(Vcb, &Policy);
    if (!Master) {
        Status = STATUS_FILE_ENCRYPTED;
        goto errorout;
    }
    if (!NT_SUCCESS(Status))
        goto errorout;

    Info = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_CRYPT_INFO), EXT2_CRYPT_MAGIC);
    if (!Info) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }
    RtlZeroMemory(Info, sizeof(EXT2_CRYPT_INFO));
    Info->Policy = Policy;
    KeInitializeEvent(&Info->Writer, SynchronizationEvent, TRUE);

    if (fscrypt_derive_key(&Policy, Master->Key, Master->Size, Key,
                           IsFile ? FSCRYPT_XTS_KEY_SIZE : FSCRYPT_CTS_KEY_SIZE)) {
        Status = STATUS_FILE_ENCRYPTED;
        goto errorout;
    }

    /* the second half of a XTS key is the one of the tweaks */
    Status = Ext2CryptInitAes(&Info->Data, Key, FSCRYPT_XTS_KEY_SIZE / 2);
    if (NT_SUCCESS(Status) && IsFile)
        Status = Ext2CryptInitAes(&Info->Tweak, Key + FSCRYPT_XTS_KEY_SIZE / 2,
                                  FSCRYPT_XTS_KEY_SIZE / 2);

    /* another thread could have done the same */
    if (NT_SUCCESS(Status) &&
        !InterlockedCompareExchangePointer((PVOID *)&Mcb->Crypt, Info, NULL))
        Info = NULL;

errorout:

    ExReleaseResourceLite(&Vcb->CryptLock);
    RtlSecureZeroMemory(Key, sizeof(Key));
    if (Info)
        Ext2CryptFreeInfo(Info);

    return Status;
}

/* decrypt a name of the directory Mcb, Out has room for FSCRYPT_NAME_MAX bytes */
BOOLEAN
Ext2CryptDecryptName(PEXT2_MCB Mcb, const char *Name, ULONG Size, PUCHAR Out, PULONG OutSize)
{
    unsigned int    Length;

    if (Size > FSCRYPT_NAME_MAX ||
        fscrypt_decrypt_name(&Mcb->Crypt->Data, (const unsigned char *)Name, Size, Out, &Length))
        return FALSE;
    *OutSize = Length;
    return TRUE;
}

/* is it the entry of Name in an encrypted directory? */
BOOLEAN
Ext2CryptMatchName(PEXT2_MCB Mcb, const char *Name, ULONG Size,
                   struct ext3_dir_entry_2 *de, const char *Limit)
{
    UCHAR   Plain[FSCRYPT_NAME_MAX + 1];
    ULONG   Length;

    if (!de->inode || de->name + de->name_len > Limit)
        return FALSE;

    if (de->name_len != fscrypt_name_size(Size, Mcb->Crypt->Policy.padding))
        return FALSE;

    return Ext2CryptDecryptName(Mcb, de->name, de->name_len, Plain, &Length) &&
           Length == Size && !_strnicmp(Name, (const char *)Plain, Size);
}

/*
 * The target of an encrypted link. It is on the disk with 2 bytes before it, its
 * encrypted size. The caller frees Target->Buffer with the tag 'NL2E'.
 */
NTSTATUS
Ext2CryptReadLink(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    OUT POEM_STRING         Target
)
{
    PUCHAR          Raw = NULL;
    PUCHAR          Plain = NULL;
    ULONG           Size = (ULONG)Mcb->Inode.i_size;
    unsigned int    Length;
    NTSTATUS        Status;

    Status = Ext2CryptPrepare(IrpContext, Vcb, Mcb);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Mcb->Inode.i_size <= 2 + FSCRYPT_BLOCK - 1 || Mcb->Inode.i_size > BLOCK_SIZE)
        return STATUS_FILE_CORRUPT_ERROR;

    Raw = Ext2AllocatePool(PagedPool, Size, 'NL2E');
    Plain = Ext2AllocatePool(PagedPool, Size, 'NL2E');
    if (!Raw || !Plain) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }
    RtlZeroMemory(Raw, Size);
    RtlZeroMemory(Plain, Size);

    if (Size < EXT2_LINKLEN_IN_INODE) {
        RtlCopyMemory(Raw, &Mcb->Inode.i_block[0], Size);
    } else {
        Status = Ext2ReadSymlink(IrpContext, Vcb, Mcb, Raw, Size, NULL);
        if (!NT_SUCCESS(Status))
            goto errorout;
    }

    Length = Raw[0] | (Raw[1] << 8);
    if (Length > Size - 2 ||
        fscrypt_decrypt_name(&Mcb->Crypt->Data, Raw + 2, Length, Plain, &Length)) {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto errorout;
    }

    /* Raw was longer: there is a zero after the target */
    Target->Buffer = (PVOID)Plain;
    Target->Length = (USHORT)Length;
    Target->MaximumLength = (USHORT)Size;
    Plain = NULL;

errorout:

    if (Raw)
        Ext2FreePool(Raw, 'NL2E');
    if (Plain)
        Ext2FreePool(Plain, 'NL2E');

    return Status;
}

static NTSTATUS
Ext2CryptDiskCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* read or write nonpaged memory. Ext2ReadSync can't be used, it needs
   PASSIVE_LEVEL and paging I/O can be at APC_LEVEL */
static NTSTATUS
Ext2CryptDiskIo(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN UCHAR                MajorFunction,
    IN LONGLONG             Lba,
    IN ULONG                Length,
    IN PUCHAR               Buffer
)
{
    PIRP                Irp;
    PMDL                Mdl;
    PIO_STACK_LOCATION  IrpSp;
    KEVENT              Event;
    NTSTATUS            Status;

    Irp = IoAllocateIrp(Vcb->TargetDeviceObject->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    Mdl = IoAllocateMdl(Buffer, Length, FALSE, FALSE, NULL);
    if (!Mdl) {
        IoFreeIrp(Irp);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp->MdlAddress = Mdl;
    Irp->UserBuffer = Buffer;
    Irp->Flags = IRP_NOCACHE;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();

    IrpSp = IoGetNextIrpStackLocation(Irp);
    IrpSp->MajorFunction = MajorFunction;
    if (MajorFunction == IRP_MJ_WRITE) {
        IrpSp->Parameters.Write.Length = Length;
        IrpSp->Parameters.Write.ByteOffset.QuadPart = Lba;
        if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)) {
            SetFlag(IrpSp->Flags, SL_WRITE_THROUGH);
        }
    } else {
        IrpSp->Parameters.Read.Length = Length;
        IrpSp->Parameters.Read.ByteOffset.QuadPart = Lba;
    }
    if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ)) {
        SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);
    }
    IoSetCompletionRoutine(Irp, Ext2CryptDiskCompletion, &Event, TRUE, TRUE, TRUE);

    IoCallDriver(Vcb->TargetDeviceObject, Irp);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    Status = Irp->IoStatus.Status;
    if (NT_SUCCESS(Status) && Irp->IoStatus.Information != Length)
        Status = STATUS_UNEXPECTED_IO_ERROR;

    IoFreeMdl(Mdl);
    IoFreeIrp(Irp);

    return Status;
}

/* read and decrypt whole blocks of a file to nonpaged memory */
static NTSTATUS
Ext2CryptReadBlocks(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONGLONG            Start,
    IN PUCHAR               Data,
    IN ULONG                Length
)
{
    PEXT2_CRYPT_INFO    Info = Mcb->Crypt;
    PEXT2_EXTENT        Chain = NULL, Extent;
    ULONG               i;
    NTSTATUS            Status;

    /* holes and blocks that were never written are zeros, not encrypted */
    RtlZeroMemory(Data, Length);

    Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, Start, Length, FALSE, &Chain);

    for (Extent = Chain; Extent && NT_SUCCESS(Status); Extent = Extent->Next) {
        Status = Ext2CryptDiskIo(IrpContext, Vcb, IRP_MJ_READ, Extent->Lba,
                                 Extent->Length, Data + Extent->Offset);
        for (i = 0; i < Extent->Length && NT_SUCCESS(Status); i += BLOCK_SIZE) {
            if (fscrypt_decrypt_block(&Info->Data, &Info->Tweak,
                                      (Start + Extent->Offset + i) >> BLOCK_BITS,
                                      Data + Extent->Offset + i, BLOCK_SIZE))
                Status = STATUS_UNSUCCESSFUL;
        }
    }

    if (Chain)
        Ext2DestroyExtentChain(Chain);

    return Status;
}

/*
 * Noncached read of an encrypted file, for the cache manager and for the user.
 * Whole blocks are read and decrypted in our own memory, what is in the buffer
 * of the request is never encrypted, even for a short time.
 */
NTSTATUS
Ext2CryptReadFile(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONGLONG            Offset,
    IN PUCHAR               Buffer,
    IN ULONG                Size
)
{
    PEXT2_CRYPT_INFO    Info = Mcb->Crypt;
    PUCHAR              Data;
    ULONG               Chunk = max(EXT2_CRYPT_CHUNK, BLOCK_SIZE);
    ULONG               Length, Skip, Copy;
    ULONGLONG           Start;
    NTSTATUS            Status = STATUS_SUCCESS;

    if (!Info || !Info->Tweak.Handle)
        return STATUS_FILE_ENCRYPTED;
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!Size)
        return STATUS_SUCCESS;

    Skip = (ULONG)(Offset & (BLOCK_SIZE - 1));
    Start = Offset - Skip;
    if ((ULONGLONG)Skip + Size < Chunk)
        Chunk = (Skip + Size + BLOCK_SIZE - 1) & ~(BLOCK_SIZE - 1);

    Data = Ext2AllocatePool(NonPagedPool, Chunk, EXT2_CRYPT_MAGIC);
    if (!Data)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Size) {

        Length = Chunk;
        if ((ULONGLONG)Skip + Size < Length)
            Length = (Skip + Size + BLOCK_SIZE - 1) & ~(BLOCK_SIZE - 1);

        Status = Ext2CryptReadBlocks(IrpContext, Vcb, Mcb, Start, Data, Length);
        if (!NT_SUCCESS(Status))
            break;

        Copy = min(Length - Skip, Size);
        RtlCopyMemory(Buffer, Data + Skip, Copy);
        Buffer += Copy;
        Size -= Copy;
        Start += Length;
        Skip = 0;
    }

    RtlSecureZeroMemory(Data, Chunk);
    Ext2FreePool(Data, EXT2_CRYPT_MAGIC);

    return Status;
}

/*
 * Noncached write of an encrypted file, for the cache manager and for the user.
 * The data is encrypted in our own memory. A block can only be encrypted as a
 * whole: what isn't written now is read from the disk first. Without Buffer the
 * range is zeroed, but its holes stay as they are.
 */
NTSTATUS
Ext2CryptWriteFile(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONGLONG            Offset,
    IN PUCHAR               Buffer OPTIONAL,
    IN ULONG                Size
)
{
    PEXT2_CRYPT_INFO    Info = Mcb->Crypt;
    PEXT2_EXTENT        Chain = NULL, Extent;
    PUCHAR              Data;
    ULONG               Chunk = max(EXT2_CRYPT_CHUNK, BLOCK_SIZE);
    ULONG               Length, Skip, Copy, Last, Done, i;
    ULONGLONG           Start;
    NTSTATUS            Status = STATUS_SUCCESS;

    if (!Info || !Info->Tweak.Handle)
        return STATUS_FILE_ENCRYPTED;
    if (!Size)
        return STATUS_SUCCESS;

    Skip = (ULONG)(Offset & (BLOCK_SIZE - 1));
    Start = Offset - Skip;
    if ((ULONGLONG)Skip + Size < Chunk)
        Chunk = (Skip + Size + BLOCK_SIZE - 1) & ~(BLOCK_SIZE - 1);

    Data = Ext2AllocatePool(NonPagedPool, Chunk, EXT2_CRYPT_MAGIC);
    if (!Data)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* two writes to different parts of a block must not overlap */
    KeWaitForSingleObject(&Info->Writer, Executive, KernelMode, FALSE, NULL);

    while (Size) {

        Length = Chunk;
        if ((ULONGLONG)Skip + Size < Length)
            Length = (Skip + Size + BLOCK_SIZE - 1) & ~(BLOCK_SIZE - 1);
        Copy = min(Length - Skip, Size);

        /* the rest of the first and of the last block */
        Last = Length - BLOCK_SIZE;
        if (Skip || (Last == 0 && Copy < BLOCK_SIZE))
            Status = Ext2CryptReadBlocks(IrpContext, Vcb, Mcb, Start, Data, BLOCK_SIZE);
        if (NT_SUCCESS(Status) && Last && Skip + Copy < Length)
            Status = Ext2CryptReadBlocks(IrpContext, Vcb, Mcb, Start + Last,
                                         Data + Last, BLOCK_SIZE);
        if (!NT_SUCCESS(Status))
            break;

        if (Buffer) {
            RtlCopyMemory(Data + Skip, Buffer, Copy);
            Buffer += Copy;
        } else {
            RtlZeroMemory(Data + Skip, Copy);
        }

        for (i = 0; i < Length && NT_SUCCESS(Status); i += BLOCK_SIZE) {
            if (fscrypt_encrypt_block(&Info->Data, &Info->Tweak, (Start + i) >> BLOCK_BITS,
                                      Data + i, BLOCK_SIZE))
                Status = STATUS_UNSUCCESSFUL;
        }
        if (!NT_SUCCESS(Status))
            break;

        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, Start, Length,
                                  Buffer != NULL, &Chain);
        Done = 0;
        for (Extent = Chain; Extent && NT_SUCCESS(Status); Extent = Extent->Next) {
            Status = Ext2CryptDiskIo(IrpContext, Vcb, IRP_MJ_WRITE, Extent->Lba,
                                     Extent->Length, Data + Extent->Offset);
            Done += Extent->Length;
        }
        if (Chain) {
            Ext2DestroyExtentChain(Chain);
            Chain = NULL;
        }
        if (NT_SUCCESS(Status) && Buffer && Done != Length)
            Status = STATUS_UNSUCCESSFUL;
        if (!NT_SUCCESS(Status))
            break;

        Size -= Copy;
        Start += Length;
        Skip = 0;
    }

    KeSetEvent(&Info->Writer, IO_NO_INCREMENT, FALSE);

    RtlSecureZeroMemory(Data, Chunk);
    Ext2FreePool(Data, EXT2_CRYPT_MAGIC);

    return Status;
}

/* can new names be added to this directory? */
NTSTATUS
Ext2CryptCheckDirectory(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Dir
)
{
    if (!IsInodeEncrypted(Vcb, &Dir->Inode))
        return STATUS_SUCCESS;

    /* its entries have another format, with a hash made with the key */
    if (ext4_is_casefolded(&Dir->Inode))
        return STATUS_NOT_SUPPORTED;

    return Ext2CryptPrepare(IrpContext, Vcb, Dir);
}

/* Everything in an encrypted directory has the policy of the directory. What
   comes from elsewhere has to be copied, Windows does it after this error. */
NTSTATUS
Ext2CryptCheckMove(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Dir,
    IN PEXT2_MCB            Mcb
)
{
    struct fscrypt_policy   Old, New;
    NTSTATUS                Status;

    if (!IsInodeEncrypted(Vcb, &Dir->Inode))
        return STATUS_SUCCESS;

    Status = Ext2CryptCheckDirectory(IrpContext, Vcb, Dir);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!IsInodeEncrypted(Vcb, &Mcb->Inode))
        return STATUS_NOT_SAME_DEVICE;

    Status = Ext2CryptReadPolicy(IrpContext, Vcb, Dir, &New);
    if (NT_SUCCESS(Status))
        Status = Ext2CryptReadPolicy(IrpContext, Vcb, Mcb, &Old);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Old.version != New.version || Old.padding != New.padding ||
        memcmp(Old.key_id, New.key_id, sizeof(Old.key_id)))
        return STATUS_NOT_SAME_DEVICE;

    return STATUS_SUCCESS;
}

/* a new inode of an encrypted directory: same policy, with a nonce of its own */
NTSTATUS
Ext2CryptNewInode(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Dir,
    IN OUT struct inode    *Inode
)
{
    struct ext4_xattr_ref   Ref;
    UCHAR                   Context[EXT2_CRYPT_CONTEXT];
    size_t                  Size;
    PEXT2_MCB               Mcb;
    NTSTATUS                Status;
    int                     rc;

    Status = Ext2CryptReadContext(IrpContext, Vcb, Dir, Context, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Size < FSCRYPT_NONCE_SIZE)
        return STATUS_FILE_CORRUPT_ERROR;

    Status = BCryptGenRandom(NULL, Context + Size - FSCRYPT_NONCE_SIZE, FSCRYPT_NONCE_SIZE,
                             BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!NT_SUCCESS(Status))
        return Status;

    /* the functions for extended attributes only use the inode of the Mcb */
    Mcb = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_MCB), EXT2_CRYPT_MAGIC);
    if (!Mcb)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Mcb, sizeof(EXT2_MCB));
    RtlZeroMemory(&Ref, sizeof(Ref));
    Mcb->Inode = *Inode;
    Mcb->Inode.i_flags |= EXT4_ENCRYPT_FL;

    rc = ext4_fs_get_xattr_ref(IrpContext, Vcb, Mcb, &Ref);
    if (!rc) {
        rc = ext4_fs_set_xattr(&Ref, EXT4_XATTR_INDEX_ENCRYPTION, FSCRYPT_XATTR_NAME,
                               sizeof(FSCRYPT_XATTR_NAME) - 1, Context, Size, FALSE);
        if (rc) {
            Ref.dirty = FALSE;
            ext4_fs_put_xattr_ref(&Ref);
        } else {
            rc = ext4_fs_put_xattr_ref(&Ref);
        }
    }
    if (!rc)
        *Inode = Mcb->Inode;
    Ext2FreePool(Mcb, EXT2_CRYPT_MAGIC);

    return Ext2WinntError(rc);
}

/* replace the name of an entry that is going to be added to the directory Dir */
NTSTATUS
Ext2CryptEncryptEntry(PEXT2_MCB Dir, struct dentry *de)
{
    PUCHAR      Name;
    ULONG       Size;

    if (!de->d_name.len || de->d_name.len > FSCRYPT_NAME_MAX)
        return STATUS_OBJECT_NAME_INVALID;

    Size = fscrypt_name_size(de->d_name.len, Dir->Crypt->Policy.padding);
    Name = Ext2AllocatePool(PagedPool, Size, 'EB2E');
    if (!Name)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (fscrypt_encrypt_name(&Dir->Crypt->Data, (const unsigned char *)de->d_name.name,
                             de->d_name.len, Name, Size)) {
        Ext2FreePool(Name, 'EB2E');
        return STATUS_UNSUCCESSFUL;
    }

    Ext2FreePool((PVOID)de->d_name.name, 'EB2E');
    de->d_name.name = (PVOID)Name;
    de->d_name.len = Size;
    return STATUS_SUCCESS;
}

/* what is written on the disk for the target of a link, see Ext2CryptReadLink */
NTSTATUS
Ext2CryptEncryptLink(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb,
    IN PCHAR        Target,
    IN ULONG        Length,
    OUT PCHAR      *Data,
    OUT PULONG      Size
)
{
    PUCHAR  Raw;
    ULONG   Max = BLOCK_SIZE - 2 - 1;

    if (!Mcb->Crypt)
        return STATUS_FILE_ENCRYPTED;
    if (!Length || Length > Max)
        return STATUS_INVALID_PARAMETER;

    Length = fscrypt_padded_size(Length, Mcb->Crypt->Policy.padding, Max);
    Raw = Ext2AllocatePool(PagedPool, Length + 2, 'NL2E');
    if (!Raw)
        return STATUS_INSUFFICIENT_RESOURCES;

    Raw[0] = (UCHAR)Length;
    Raw[1] = (UCHAR)(Length >> 8);
    if (fscrypt_encrypt_name(&Mcb->Crypt->Data, (const unsigned char *)Target,
                             (ULONG)strlen(Target), Raw + 2, Length)) {
        Ext2FreePool(Raw, 'NL2E');
        return STATUS_UNSUCCESSFUL;
    }

    *Data = (PCHAR)Raw;
    *Size = Length + 2;
    return STATUS_SUCCESS;
}

/* forget what is known about files that are not in use */
static VOID
Ext2CryptDropUnused(PEXT2_VCB Vcb)
{
    PEXT2_MCB   Mcb, Next;

    while ((Mcb = Ext2FirstUnusedMcb(Vcb, TRUE, Vcb->NumOfMcb)) != NULL) {
        for (; Mcb; Mcb = Next) {
            Next = Mcb->Next;
            Ext2FreeMcb(Vcb, Mcb);
        }
    }
}

/* give a key to the driver. Mcb is the encrypted file or directory it is for, or
   NULL if the request was sent to the volume */
static NTSTATUS
Ext2CryptAddKey(
    IN PEXT2_IRP_CONTEXT        IrpContext,
    IN PEXT2_VCB                Vcb,
    IN PEXT2_MCB                Mcb,
    IN OUT PEXT2_ENCRYPTION_KEY Request
)
{
    struct fscrypt_policy   Policy;
    PEXT2_MASTER_KEY        Key;
    PLIST_ENTRY             Link;
    NTSTATUS                Status;

    if (Request->KeySize < FSCRYPT_MIN_KEY_SIZE || Request->KeySize > FSCRYPT_MAX_KEY_SIZE)
        return STATUS_INVALID_PARAMETER;

    Status = Ext2CryptOpen();
    if (!NT_SUCCESS(Status))
        return Status;

    Key = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_MASTER_KEY), EXT2_CRYPT_MAGIC);
    if (!Key)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Key, sizeof(EXT2_MASTER_KEY));
    Key->Size = Request->KeySize;
    RtlCopyMemory(Key->Key, Request->Key, Request->KeySize);

    if (fscrypt_key_descriptor(Key->Key, Key->Size, Key->Descriptor) ||
        fscrypt_key_identifier(Key->Key, Key->Size, Key->Identifier)) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }

    /* is it the right one? */
    if (Mcb) {
        if (!IsInodeEncrypted(Vcb, &Mcb->Inode)) {
            Status = STATUS_FILE_NOT_ENCRYPTED;
            goto errorout;
        }
        Status = Ext2CryptReadPolicy(IrpContext, Vcb, Mcb, &Policy);
        if (!NT_SUCCESS(Status))
            goto errorout;
        if (Policy.version == 1 ?
                memcmp(Policy.key_id, Key->Descriptor, FSCRYPT_DESCRIPTOR_SIZE) :
                memcmp(Policy.key_id, Key->Identifier, FSCRYPT_IDENTIFIER_SIZE)) {
            Status = STATUS_WRONG_PASSWORD;
            goto errorout;
        }
    }

    RtlCopyMemory(Request->Identifier, Key->Identifier, FSCRYPT_IDENTIFIER_SIZE);

    ExAcquireResourceExclusiveLite(&Vcb->CryptLock, TRUE);
    for (Link = Vcb->CryptKeys.Flink; Link != &Vcb->CryptKeys; Link = Link->Flink) {
        if (!memcmp(CONTAINING_RECORD(Link, EXT2_MASTER_KEY, Link)->Identifier,
                    Key->Identifier, FSCRYPT_IDENTIFIER_SIZE))
            break;
    }
    if (Link == &Vcb->CryptKeys) {
        if (Vcb->CryptKeyCount < EXT2_MAX_MASTER_KEYS) {
            InsertTailList(&Vcb->CryptKeys, &Key->Link);
            Vcb->CryptKeyCount++;
            Key = NULL;
        } else {
            Status = STATUS_QUOTA_EXCEEDED;
        }
    }
    ExReleaseResourceLite(&Vcb->CryptLock);

    /* links that couldn't be followed without the key */
    if (NT_SUCCESS(Status))
        Ext2CryptDropUnused(Vcb);

errorout:

    if (Key) {
        RtlSecureZeroMemory(Key, sizeof(EXT2_MASTER_KEY));
        Ext2FreePool(Key, EXT2_CRYPT_MAGIC);
    }
    return Status;
}

/* lock again: what is open stays readable until it is closed, like in Linux */
static NTSTATUS
Ext2CryptRemoveKey(PEXT2_VCB Vcb, PEXT2_ENCRYPTION_KEY Request)
{
    static const UCHAR  All[FSCRYPT_IDENTIFIER_SIZE] = { 0 };
    PLIST_ENTRY         Link;
    PEXT2_MCB           Mcb;
    PEXT2_CRYPT_INFO    Info;
    BOOLEAN             Everything;

    Everything = !memcmp(Request->Identifier, All, sizeof(All));
    if (!Ext2CryptForgetKeys(Vcb, Everything ? NULL : Request->Identifier))
        return STATUS_NOT_FOUND;

    /* the names and the keys of what is not in use */
    Ext2CryptDropUnused(Vcb);

    Request->Busy = 0;
    ExAcquireResourceSharedLite(&Vcb->FcbLock, TRUE);
    ExAcquireResourceSharedLite(&Vcb->McbLock, TRUE);
    for (Link = Vcb->McbList.Flink; Link != &Vcb->McbList; Link = Link->Flink) {
        Mcb = CONTAINING_RECORD(Link, EXT2_MCB, Link);
        Info = Mcb->Crypt;
        if (Info && Mcb->Fcb && Mcb->Fcb->OpenHandleCount &&
            (Everything || (Info->Policy.version == 2 &&
             !memcmp(Info->Policy.key_id, Request->Identifier, FSCRYPT_IDENTIFIER_SIZE))))
            Request->Busy++;
    }
    ExReleaseResourceLite(&Vcb->McbLock);
    ExReleaseResourceLite(&Vcb->FcbLock);

    return STATUS_SUCCESS;
}

/* STATUS_NOT_FOUND if the driver doesn't have the key */
static NTSTATUS
Ext2CryptQueryKey(PEXT2_VCB Vcb, PEXT2_ENCRYPTION_KEY Request)
{
    struct fscrypt_policy   Policy = { 0 };
    NTSTATUS                Status = STATUS_SUCCESS;

    if (Request->KeySize != 0 && Request->KeySize != FSCRYPT_DESCRIPTOR_SIZE &&
        Request->KeySize != FSCRYPT_IDENTIFIER_SIZE)
        return STATUS_INVALID_PARAMETER;

    ExAcquireResourceSharedLite(&Vcb->CryptLock, TRUE);
    if (Request->KeySize) {
        Policy.version = Request->KeySize == FSCRYPT_DESCRIPTOR_SIZE ? 1 : 2;
        RtlCopyMemory(Policy.key_id, Request->Identifier, Request->KeySize);
        if (!Ext2CryptFindKey(Vcb, &Policy))
            Status = STATUS_NOT_FOUND;
    }
    Request->Busy = Vcb->CryptKeyCount;
    ExReleaseResourceLite(&Vcb->CryptLock);

    return Status;
}

/* FSCTL_EXT2_ENCRYPTION_KEY */
NTSTATUS
Ext2CryptControl(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                            Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION     IrpSp;
    PEXT2_VCB                       Vcb;
    PEXT2_FCB                       Fcb;
    PEXT2_MCB                       Mcb = NULL;
    PEXT2_ENCRYPTION_KEY            Request;
    ULONG                           InputLength, OutputLength;
    NTSTATUS                        Status = STATUS_INVALID_DEVICE_REQUEST;

    IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
    Request = Irp->AssociatedIrp.SystemBuffer;
    InputLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
    OutputLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;

    __try {

        if (IsExt2FsDevice(IrpContext->DeviceObject))
            __leave;

        Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;
        if (!IsMounted(Vcb) || IsDispending(Vcb)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }
        if (!EXT3_HAS_INCOMPAT_FEATURE(&Vcb->sb, EXT4_FEATURE_INCOMPAT_ENCRYPT))
            __leave;

        if (!Request || InputLength < sizeof(EXT2_ENCRYPTION_KEY) ||
            OutputLength < sizeof(EXT2_ENCRYPTION_KEY) ||
            Request->Magic != EXT2_ENCRYPTION_KEY_MAGIC) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Fcb = (PEXT2_FCB)IrpContext->FileObject->FsContext;
        if (Fcb && Fcb->Identifier.Type == EXT2FCB)
            Mcb = Fcb->Mcb;

        /* the root can't be encrypted: it stands for the volume, which only an
           administrator could open */
        if (Mcb && IsMcbRoot(Mcb))
            Mcb = NULL;

        switch (Request->Command) {
        case EXT2_ENCRYPTION_KEY_ADD:
            Status = Ext2CryptAddKey(IrpContext, Vcb, Mcb, Request);
            break;
        case EXT2_ENCRYPTION_KEY_REMOVE:
            Status = Ext2CryptRemoveKey(Vcb, Request);
            break;
        case EXT2_ENCRYPTION_KEY_QUERY:
            Status = Ext2CryptQueryKey(Vcb, Request);
            break;
        default:
            Status = STATUS_INVALID_PARAMETER;
        }

    } __finally {

        /* the I/O manager frees this memory without clearing it */
        if (Request && InputLength)
            RtlSecureZeroMemory(Request, min(InputLength, (ULONG)FIELD_OFFSET(EXT2_ENCRYPTION_KEY, Identifier)));

        if (!IrpContext->ExceptionInProgress) {
            Irp->IoStatus.Information = NT_SUCCESS(Status) ? sizeof(EXT2_ENCRYPTION_KEY) : 0;
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}
