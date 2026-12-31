/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             extkey.cpp
 * PURPOSE:          "Unlock" and "Lock" in the menu of a volume with encrypted
 *                   directories, or that is encrypted itself (LUKS). The volumes
 *                   without a letter are in the menu of "This PC". The passphrase is
 *                   asked with the window of Windows, the key is made here and only
 *                   given to the driver: neither is ever written anywhere. "Encrypt" is in
 *                   encrypt.cpp.
 */

#include <windows.h>
#include <winioctl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <wincred.h>
#include <bcrypt.h>
#include <new>

typedef unsigned char __u8;
#ifndef IRP_MJ_MAXIMUM_FUNCTION
#define IRP_MJ_MAXIMUM_FUNCTION 0x1b
#endif
#include "../Ext4Fsd/include/common.h"
#include "extkey.h"
extern "C" {
#include "keyfile.h"
#include "luksconv.h"
#include "lvm.h"
}

/* {6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F} */
static const GUID CLSID_ExtKey =
    { 0x6e1b2c94, 0x0f57, 0x4d0b, { 0x9c, 0x3e, 0x7a, 0x5d, 0x21, 0xc8, 0xb6, 0x4f } };
#define CLSID_TEXT  L"{6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F}"

/* the same for "This PC", that is only in the menu of folders: Windows doesn't let
   administrators change the class of "This PC" itself */
static const GUID CLSID_ExtKeyComputer =
    { 0x6e1b2c95, 0x0f57, 0x4d0b, { 0x9c, 0x3e, 0x7a, 0x5d, 0x21, 0xc8, 0xb6, 0x4f } };
#define CLSID_TEXT2 L"{6E1B2C95-0F57-4D0B-9C3E-7A5D21C8B64F}"
#define COMPUTER    L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"

/* name of the driver in the menus */
#define DRIVER_NAME     L"Ext2Fsd"

#define MAX_POLICIES    64
#define MAX_VOLUMES     256     /* highest N of \Device\HarddiskVolumeN */
#define MAX_ITEMS       32      /* in a menu */
#define MAX_FILE        65536

/* missing in some versions of the headers */
#ifndef CRED_PACK_GENERIC_CREDENTIALS
#define CRED_PACK_GENERIC_CREDENTIALS 0x4
#endif

static HINSTANCE    g_Instance;
static LONG         g_Count;        /* objects and threads that use this library */

/* texts ********************************************************************/

enum { T_UNLOCK, T_LOCK, T_HELP_UNLOCK, T_HELP_LOCK, T_MESSAGE, T_CHECKING, T_REMAIN,
       T_NO_PASSPHRASE, T_BUSY, T_FAILED, T_LUKS_UNLOCK, T_LUKS_LOCK, T_HELP_LUKS_UNLOCK,
       T_HELP_LUKS_LOCK, T_LUKS_MESSAGE, T_LUKS_PLACE, T_LUKS_CONTENT, T_LUKS_UNKNOWN,
       T_LUKS_CIPHER, T_LUKS_DAMAGED, T_LUKS_BUSY, T_LVM_NONE, T_LVM_SKIPPED,
       T_LVM_HIBERNATED, T_LUKS_ENCRYPT, T_HELP_LUKS_ENCRYPT, T_COUNT };

static const WCHAR *const g_Text[2][T_COUNT] = {
    { L"Unlock...", L"Lock",
      L"Opens the encrypted folders of this disk with their passphrase",
      L"Closes the encrypted folders of this disk",
      L"Enter the passphrase of the encrypted folders of disk %c:. Once unlocked, all "
      L"users of this computer can read them, until they are locked or the disk is removed.",
      L"Checking the passphrase...",
      L"The folders of this passphrase are unlocked. Others have another passphrase and "
      L"are still locked: %u.",
      L"The encrypted folders of this disk can't be opened with a passphrase.",
      L"The folders are locked, but files are still open: %u. They can be read until the "
      L"programs that use them are closed.",
      L"The operation failed (error %u). Nothing was changed on the disk.",
      L"Unlock with " DRIVER_NAME, L"Lock",
      L"Opens this encrypted volume (LUKS) with its passphrase",
      L"Closes this encrypted volume (LUKS)",
      L"Enter the passphrase of the encrypted volume (LUKS) %s. Once unlocked, all users of "
      L"this computer can read and modify it, until it is locked, the disk is removed or the "
      L"computer is shut down.",
      L"disk %u, partition %u",
      L"The passphrase is right, but this volume contains %s, and " DRIVER_NAME L" only reads "
      L"ext2, ext3 and ext4. It stays locked, nothing was changed.",
      L"something unknown",
      L"This volume can't be unlocked: it isn't encrypted with AES-XTS, or its encryption was "
      L"being changed. Nothing was changed on the disk.",
      L"This volume can't be unlocked: its LUKS header is damaged. Nothing was changed on the "
      L"disk.",
      L"Files or windows of this volume are still open. Lock it now? The programs that use it "
      L"will no longer be able to use it.",
      L"The passphrase is right, but none of the logical volumes (LVM) of this volume can be "
      L"read by " DRIVER_NAME L": it only reads ext2, ext3 and ext4, on a single disk. It stays "
      L"locked, nothing was changed.",
      L"This volume is unlocked. Some of its logical volumes (LVM) can't be read, because they "
      L"are on several disks or of an unknown kind: %u.",
      L"This volume is unlocked, but can only be read: Linux is hibernated, and what is changed "
      L"now would damage it. To modify it, start Linux, then shut it down completely.",
      L"Encrypt with " DRIVER_NAME,
      L"Encrypts this volume with its files (LUKS), with a passphrase" },
    { L"D\x00e9verrouiller...", L"Verrouiller",
      L"Ouvre les dossiers chiffr\x00e9s de ce disque avec leur mot de passe",
      L"Referme les dossiers chiffr\x00e9s de ce disque",
      L"Entrez le mot de passe des dossiers chiffr\x00e9s du disque %c:. Une fois "
      L"d\x00e9verrouill\x00e9s, tous les utilisateurs de cet ordinateur peuvent les lire, "
      L"jusqu'au verrouillage ou au retrait du disque.",
      L"V\x00e9rification du mot de passe...",
      L"Les dossiers de ce mot de passe sont d\x00e9verrouill\x00e9s. D'autres ont un autre "
      L"mot de passe et restent verrouill\x00e9s : %u.",
      L"Les dossiers chiffr\x00e9s de ce disque ne peuvent pas \x00eatre ouverts avec un mot "
      L"de passe.",
      L"Les dossiers sont verrouill\x00e9s, mais des fichiers sont encore ouverts : %u. Ils "
      L"restent lisibles jusqu'\x00e0 la fermeture des programmes qui les utilisent.",
      L"L'op\x00e9ration a \x00e9" L"chou\x00e9 (erreur %u). Rien n'a chang\x00e9 sur le disque.",
      L"D\x00e9verrouiller avec " DRIVER_NAME, L"Verrouiller",
      L"Ouvre ce volume chiffr\x00e9 (LUKS) avec son mot de passe",
      L"Referme ce volume chiffr\x00e9 (LUKS)",
      L"Entrez le mot de passe du volume chiffr\x00e9 (LUKS) %s. Une fois "
      L"d\x00e9verrouill\x00e9, tous les utilisateurs de cet ordinateur peuvent le lire et le "
      L"modifier, jusqu'au verrouillage, au retrait du disque ou \x00e0 l'arr\x00eat de "
      L"l'ordinateur.",
      L"disque %u, partition %u",
      L"Le mot de passe est bon, mais ce volume contient %s, et " DRIVER_NAME L" ne lit que "
      L"ext2, ext3 et ext4. Il reste verrouill\x00e9, rien n'a chang\x00e9.",
      L"un format inconnu",
      L"Ce volume ne peut pas \x00eatre d\x00e9verrouill\x00e9 : il n'est pas chiffr\x00e9 en "
      L"AES-XTS, ou son chiffrement \x00e9tait en cours de changement. Rien n'a chang\x00e9 sur "
      L"le disque.",
      L"Ce volume ne peut pas \x00eatre d\x00e9verrouill\x00e9 : son en-t\x00eate LUKS est "
      L"ab\x00eem\x00e9. Rien n'a chang\x00e9 sur le disque.",
      L"Des fichiers ou des fen\x00eatres de ce volume sont encore ouverts. Le verrouiller "
      L"maintenant ? Les programmes qui l'utilisent ne pourront plus y acc\x00e9" L"der.",
      L"Le mot de passe est bon, mais " DRIVER_NAME L" ne peut lire aucun des volumes logiques "
      L"(LVM) de ce volume : il ne lit que ext2, ext3 et ext4, sur un seul disque. Il reste "
      L"verrouill\x00e9, rien n'a chang\x00e9.",
      L"Ce volume est d\x00e9verrouill\x00e9. Certains de ses volumes logiques (LVM) ne peuvent "
      L"pas \x00eatre lus, car ils sont sur plusieurs disques ou d'un type inconnu : %u.",
      L"Ce volume est d\x00e9verrouill\x00e9, mais en lecture seule : Linux est en veille "
      L"prolong\x00e9" L"e, et ce qui serait modifi\x00e9 maintenant l'ab\x00eemerait. Pour le "
      L"modifier, d\x00e9marrez Linux, puis arr\x00eatez-le compl\x00e8tement.",
      L"Chiffrer avec " DRIVER_NAME,
      L"Chiffre ce volume avec ses fichiers (LUKS), avec un mot de passe" }
};

static const WCHAR *
Text(int Id)
{
    return g_Text[PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH][Id];
}

static void
Show(HWND Window, WCHAR Drive, int Id, ULONG Value, UINT Icon)
{
    WCHAR Title[8] = { Drive, L':', 0 }, Message[512];

    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(Id), Value);
    MessageBoxW(Window, Message, Title, MB_OK | MB_SETFOREGROUND | Icon);
}

/* calculations of Windows ***************************************************/

extern "C" int
kf_hmac_sha256(const unsigned char *key, size_t key_size,
               const unsigned char *a, size_t a_size,
               const unsigned char *b, size_t b_size, unsigned char *mac)
{
    BCRYPT_ALG_HANDLE   Alg = NULL;
    BCRYPT_HASH_HANDLE  Hash = NULL;
    NTSTATUS            Status;

    Status = BCryptOpenAlgorithmProvider(&Alg, BCRYPT_SHA256_ALGORITHM, NULL,
                                         BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (Status >= 0)
        Status = BCryptCreateHash(Alg, &Hash, NULL, 0, (PUCHAR)key, (ULONG)key_size, 0);
    if (Status >= 0)
        Status = BCryptHashData(Hash, (PUCHAR)a, (ULONG)a_size, 0);
    if (Status >= 0 && b_size)
        Status = BCryptHashData(Hash, (PUCHAR)b, (ULONG)b_size, 0);
    if (Status >= 0)
        Status = BCryptFinishHash(Hash, mac, 32, 0);
    if (Hash)
        BCryptDestroyHash(Hash);
    if (Alg)
        BCryptCloseAlgorithmProvider(Alg, 0);
    return Status < 0;
}

extern "C" int
kf_aes256_encrypt(const unsigned char *key, unsigned char *data, size_t size)
{
    BCRYPT_ALG_HANDLE   Alg = NULL;
    BCRYPT_KEY_HANDLE   Key = NULL;
    ULONG               Done;
    NTSTATUS            Status;

    Status = BCryptOpenAlgorithmProvider(&Alg, BCRYPT_AES_ALGORITHM, NULL, 0);
    if (Status >= 0)
        Status = BCryptSetProperty(Alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                                   sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
    if (Status >= 0)
        Status = BCryptGenerateSymmetricKey(Alg, &Key, NULL, 0, (PUCHAR)key, 32, 0);
    if (Status >= 0)
        Status = BCryptEncrypt(Key, data, (ULONG)size, NULL, NULL, 0, data, (ULONG)size, &Done, 0);
    if (Key)
        BCryptDestroyKey(Key);
    if (Alg)
        BCryptCloseAlgorithmProvider(Alg, 0);
    return Status < 0;
}

static const WCHAR *
HashName(int Hash)
{
    return Hash == LK_SHA1 ? BCRYPT_SHA1_ALGORITHM :
           Hash == LK_SHA256 ? BCRYPT_SHA256_ALGORITHM : BCRYPT_SHA512_ALGORITHM;
}

extern "C" int
lk_hash(int hash, const unsigned char *a, size_t a_size,
        const unsigned char *b, size_t b_size, unsigned char *out)
{
    /* called for each stripe of a key: opened once */
    static BCRYPT_ALG_HANDLE    Algorithms[LK_SHA512 + 1];
    BCRYPT_ALG_HANDLE           Alg = Algorithms[hash];
    BCRYPT_HASH_HANDLE          Hash = NULL;
    NTSTATUS                    Status = 0;

    if (!Alg) {
        Status = BCryptOpenAlgorithmProvider(&Alg, HashName(hash), NULL, 0);
        if (Status >= 0 && InterlockedCompareExchangePointer(&Algorithms[hash], Alg, NULL)) {
            BCryptCloseAlgorithmProvider(Alg, 0);
            Alg = Algorithms[hash];
        }
    }
    if (Status >= 0)
        Status = BCryptCreateHash(Alg, &Hash, NULL, 0, NULL, 0, 0);
    if (Status >= 0)
        Status = BCryptHashData(Hash, (PUCHAR)a, (ULONG)a_size, 0);
    if (Status >= 0 && b_size)
        Status = BCryptHashData(Hash, (PUCHAR)b, (ULONG)b_size, 0);
    if (Status >= 0)
        Status = BCryptFinishHash(Hash, out, hash == LK_SHA1 ? 20 : hash == LK_SHA256 ? 32 : 64, 0);
    if (Hash)
        BCryptDestroyHash(Hash);
    return Status < 0;
}

extern "C" int
lk_pbkdf2(int hash, const char *pass, size_t pass_size, const unsigned char *salt,
          size_t salt_size, unsigned int iterations, unsigned char *out, size_t size)
{
    BCRYPT_ALG_HANDLE   Alg = NULL;
    NTSTATUS            Status;

    Status = BCryptOpenAlgorithmProvider(&Alg, HashName(hash), NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (Status >= 0) {
        Status = BCryptDeriveKeyPBKDF2(Alg, (PUCHAR)pass, (ULONG)pass_size, (PUCHAR)salt,
                                       (ULONG)salt_size, iterations, out, (ULONG)size, 0);
        BCryptCloseAlgorithmProvider(Alg, 0);
    }
    return Status < 0;
}

extern "C" int
lk_aes(const unsigned char *key, size_t key_size, unsigned char *data, size_t size, int encrypt)
{
    BCRYPT_ALG_HANDLE   Alg = NULL;
    BCRYPT_KEY_HANDLE   Key = NULL;
    ULONG               Done;
    NTSTATUS            Status;

    Status = BCryptOpenAlgorithmProvider(&Alg, BCRYPT_AES_ALGORITHM, NULL, 0);
    if (Status >= 0)
        Status = BCryptSetProperty(Alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                                   sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
    if (Status >= 0)
        Status = BCryptGenerateSymmetricKey(Alg, &Key, NULL, 0, (PUCHAR)key, (ULONG)key_size, 0);
    if (Status >= 0)
        Status = (encrypt ? BCryptEncrypt : BCryptDecrypt)
                 (Key, data, (ULONG)size, NULL, NULL, 0, data, (ULONG)size, &Done, 0);
    if (Key)
        BCryptDestroyKey(Key);
    if (Alg)
        BCryptCloseAlgorithmProvider(Alg, 0);
    return Status < 0;
}

/* driver ********************************************************************/

static DWORD
Send(WCHAR Drive, EXT2_ENCRYPTION_KEY *Request)
{
    WCHAR   Name[] = L"X:\\";
    HANDLE  Volume;
    DWORD   Done, Error = ERROR_SUCCESS;

    Name[0] = Drive;
    Request->Magic = EXT2_ENCRYPTION_KEY_MAGIC;
    Volume = CreateFileW(Name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (Volume == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!DeviceIoControl(Volume, FSCTL_EXT2_ENCRYPTION_KEY, Request, sizeof(*Request),
                         Request, sizeof(*Request), &Done, NULL))
        Error = GetLastError();
    CloseHandle(Volume);
    return Error;
}

/* does the driver have the key of this policy? */
static BOOL
IsUnlocked(WCHAR Drive, const char *Id)
{
    EXT2_ENCRYPTION_KEY Request = { 0 };
    ULONG               i, Size = (ULONG)strlen(Id) / 2;

    for (i = 0; i < Size * 2; i++) {
        UCHAR Digit = (UCHAR)(Id[i] <= '9' ? Id[i] - '0' : Id[i] - 'a' + 10);
        Request.Identifier[i / 2] = (UCHAR)(Request.Identifier[i / 2] << 4 | Digit);
    }
    Request.Command = EXT2_ENCRYPTION_KEY_QUERY;
    Request.KeySize = Size;
    return Send(Drive, &Request) == ERROR_SUCCESS;
}

/* number of keys of the driver, or -1 if it isn't a volume that can have some. The
   menu calls it for every disk */
static int
CountKeys(WCHAR Drive)
{
    EXT2_ENCRYPTION_KEY Request = { 0 };
    WCHAR               Root[] = L"X:\\", Name[32];

    Root[0] = Drive;
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, Name, ARRAYSIZE(Name)) ||
        _wcsnicmp(Name, L"EXT", 3))
        return -1;
    Request.Command = EXT2_ENCRYPTION_KEY_QUERY;
    if (Send(Drive, &Request) != ERROR_SUCCESS)
        return -1;
    return (int)Request.Busy;
}

/* the driver itself, that knows the volumes without a letter. Extra bytes are returned
   after the request, and More bytes are given after it */
static DWORD
SendLuks(EXT2_LUKS *Request, ULONG Extra, ULONG More = 0)
{
    HANDLE  Driver;
    DWORD   Done, Size = sizeof(*Request) + Extra, Error = ERROR_SUCCESS;

    Request->Magic = EXT2_LUKS_MAGIC;
    Driver = CreateFileW(L"\\\\.\\Ext2Fsd", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (Driver == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!DeviceIoControl(Driver, IOCTL_APP_LUKS, Request, sizeof(*Request) + More, Request, Size,
                         &Done, NULL))
        Error = GetLastError();
    else if (Done != Size)
        Error = ERROR_HANDLE_EOF;
    CloseHandle(Driver);
    return Error;
}

/* the driver erases the key of what it returns: keep the one of the request */
static DWORD
SendKey(EXT2_LUKS *Request)
{
    EXT2_LUKS   Copy = *Request;
    DWORD       Error = SendLuks(&Copy, 0);

    if (Error == ERROR_SUCCESS) {
        Request->State = Copy.State;
        Request->Content = Copy.Content;
    }
    SecureZeroMemory(&Copy, sizeof(Copy));
    return Error;
}

/* N of \Device\HarddiskVolumeN, or 0. For a logical volume (LVM) of a LUKS volume, it
   is the N of this one */
static ULONG
VolumeNumber(WCHAR Drive, BOOL *Logical = NULL)
{
    static const WCHAR  Prefix[] = L"\\Device\\HarddiskVolume";
    static const WCHAR  LogicalPrefix[] = L"\\Device\\Ext2LuksVolume";
    EXT2_LUKS           Request = { 0 };
    WCHAR               Name[] = L"X:", Target[MAX_PATH];

    if (Logical)
        *Logical = FALSE;
    Name[0] = Drive;
    if (!QueryDosDeviceW(Name, Target, ARRAYSIZE(Target)))
        return 0;
    if (!_wcsnicmp(Target, Prefix, ARRAYSIZE(Prefix) - 1))
        return wcstoul(Target + ARRAYSIZE(Prefix) - 1, NULL, 10);
    if (_wcsnicmp(Target, LogicalPrefix, ARRAYSIZE(LogicalPrefix) - 1))
        return 0;
    if (Logical)
        *Logical = TRUE;
    Request.Command = EXT2_LUKS_OWNER;
    Request.Volume = wcstoul(Target + ARRAYSIZE(LogicalPrefix) - 1, NULL, 10);
    return SendLuks(&Request, 0) == ERROR_SUCCESS ? Request.Volume : 0;
}

WCHAR
VolumeLetter(ULONG Volume)
{
    WCHAR Drive;
    BOOL  Logical;

    for (Drive = L'A'; Drive <= L'Z'; Drive++) {
        if (VolumeNumber(Drive, &Logical) == Volume && !Logical)
            return Drive;
    }
    return 0;
}

/* a bit for each letter of the volume, or of its logical volumes */
static DWORD
VolumeLetters(ULONG Volume)
{
    DWORD Letters = 0;
    WCHAR Drive;

    for (Drive = L'A'; Drive <= L'Z'; Drive++) {
        if (VolumeNumber(Drive) == Volume)
            Letters |= 1 << (Drive - L'A');
    }
    return Letters;
}

/* EXT2_LUKS_NONE, EXT2_LUKS_LOCKED or EXT2_LUKS_UNLOCKED */
static ULONG
LuksState(ULONG Volume, ULONGLONG *Size)
{
    EXT2_LUKS Request = { 0 };

    if (!Volume)
        return EXT2_LUKS_NONE;
    Request.Command = EXT2_LUKS_QUERY;
    Request.Volume = Volume;
    if (SendLuks(&Request, 0) != ERROR_SUCCESS)
        return EXT2_LUKS_NONE;
    if (Size)
        *Size = Request.Size;
    return Request.State;
}

/* for lk_open_header and lk_open, Context is the number of the volume */
static int
ReadLuks(void *Context, unsigned long long Offset, void *Data, size_t Size)
{
    const ULONG     Max = 512 * 1024;
    EXT2_LUKS      *Request;
    ULONG           Part;
    DWORD           Error = ERROR_SUCCESS;

    Request = (EXT2_LUKS *)HeapAlloc(GetProcessHeap(), 0, sizeof(*Request) + Max);
    if (!Request)
        return 1;
    while (Size && Error == ERROR_SUCCESS) {
        Part = Size < Max ? (ULONG)Size : Max;
        ZeroMemory(Request, sizeof(*Request));
        Request->Command = EXT2_LUKS_READ;
        Request->Volume = *(ULONG *)Context;
        Request->Offset = Offset;
        Error = SendLuks(Request, Part);
        if (Error == ERROR_SUCCESS)
            CopyMemory(Data, Request + 1, Part);
        Offset += Part;
        Data = (PUCHAR)Data + Part;
        Size -= Part;
    }
    HeapFree(GetProcessHeap(), 0, Request);
    return Error != ERROR_SUCCESS;
}

/* how the user can recognize a volume: letter, label, size and place */
void
DescribeLuks(ULONG Volume, WCHAR *Out, size_t Max)
{
    WCHAR                   Name[64], Label[64] = L"", Bytes[32] = L"", Place[64] = L"";
    WCHAR                   Drive = VolumeLetter(Volume);
    struct lk_volume       *Header;
    STORAGE_DEVICE_NUMBER   Number;
    ULONGLONG               Size = 0;
    HANDLE                  Device;
    DWORD                   Done;

    LuksState(Volume, &Size);
    StrFormatByteSizeW((LONGLONG)Size, Bytes, ARRAYSIZE(Bytes));

    Header = (struct lk_volume *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Header));
    if (Header) {
        lk_open_header(ReadLuks, &Volume, Header);
        MultiByteToWideChar(CP_UTF8, 0, Header->label, -1, Label, ARRAYSIZE(Label));
        Label[ARRAYSIZE(Label) - 1] = 0;
        HeapFree(GetProcessHeap(), 0, Header);
    }

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume%u", Volume);
    Device = CreateFileW(Name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Device != INVALID_HANDLE_VALUE) {
        if (DeviceIoControl(Device, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number,
                            sizeof(Number), &Done, NULL))
            StringCchPrintfW(Place, ARRAYSIZE(Place), Text(T_LUKS_PLACE), Number.DeviceNumber,
                             Number.PartitionNumber);
        CloseHandle(Device);
    }

    Out[0] = 0;
    if (Drive)
        StringCchPrintfW(Out, Max, L"%c: ", Drive);
    if (Label[0]) {
        StringCchCatW(Out, Max, Label);
        StringCchCatW(Out, Max, L", ");
    }
    StringCchCatW(Out, Max, Bytes);
    if (Place[0]) {
        StringCchCatW(Out, Max, L" (");
        StringCchCatW(Out, Max, Place);
        StringCchCatW(Out, Max, L")");
    }
}

const WCHAR *
EncryptTitle(void)
{
    return Text(T_LUKS_ENCRYPT);
}

BOOL
IsExtDrive(WCHAR Drive)
{
    WCHAR Root[] = L"X:\\", Name[16];

    Root[0] = Drive;
    return GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, Name, ARRAYSIZE(Name)) &&
           (!lstrcmpiW(Name, L"EXT2") || !lstrcmpiW(Name, L"EXT3") || !lstrcmpiW(Name, L"EXT4"));
}

/* files of fscrypt ***********************************************************/

static BOOL
ReadSmallFile(const WCHAR *Name, PUCHAR Buffer, DWORD *Size)
{
    HANDLE  File;
    BOOL    Good;

    File = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Good = ReadFile(File, Buffer, MAX_FILE, Size, NULL) && *Size && *Size < MAX_FILE;
    CloseHandle(File);
    return Good;
}

/* the policies of a volume whose key isn't in the driver. Policies can be NULL, to
   only know if there is one */
static ULONG
ListLocked(WCHAR Drive, struct kf_policy *Policies, ULONG Max)
{
    WIN32_FIND_DATAW    Found;
    HANDLE              Find;
    WCHAR               Name[MAX_PATH];
    char                Id[KF_MAX_ID + 1];
    PUCHAR              Buffer = NULL;
    DWORD               Size;
    ULONG               Count = 0, i;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"%c:\\.fscrypt\\policies\\*", Drive);
    Find = FindFirstFileW(Name, &Found);
    if (Find == INVALID_HANDLE_VALUE)
        return 0;
    if (Policies)
        Buffer = (PUCHAR)HeapAlloc(GetProcessHeap(), 0, MAX_FILE);

    do {
        /* the file has the name of the policy: 8 or 16 bytes */
        for (i = 0; i <= KF_MAX_ID && ((Found.cFileName[i] >= L'0' && Found.cFileName[i] <= L'9') ||
                                       (Found.cFileName[i] >= L'a' && Found.cFileName[i] <= L'f')); i++) {
            if (i < KF_MAX_ID)
                Id[i] = (char)Found.cFileName[i];
        }
        if (Found.cFileName[i] || (i != 16 && i != 32))
            continue;
        Id[i] = 0;
        if (IsUnlocked(Drive, Id))
            continue;
        if (!Policies) {
            Count = 1;
            break;
        }
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"%c:\\.fscrypt\\policies\\%s", Drive, Found.cFileName);
        if (Buffer && ReadSmallFile(Name, Buffer, &Size) &&
            kf_parse_policy(Buffer, Size, &Policies[Count]) == KF_OK &&
            !strcmp(Policies[Count].id, Id))
            Count++;
    } while (Count < Max && FindNextFileW(Find, &Found));

    FindClose(Find);
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    return Count;
}

/* try the passphrase with all that is locked. Returns the number of policies that were
   unlocked, *Tried is the number of protectors with a passphrase */
static ULONG
TryPassphrase(WCHAR Drive, struct kf_policy *Policies, PBOOL Open, ULONG Count,
              const char *Secret, ULONG *Tried, DWORD *Error)
{
    struct kf_protector Protector;
    EXT2_ENCRYPTION_KEY Request;
    char                Done[MAX_POLICIES][KF_MAX_ID + 1];
    WCHAR               Name[MAX_PATH];
    PUCHAR              Buffer;
    UCHAR               Key[KF_WRAPPING_KEY];
    unsigned int        Size;
    ULONG               Unlocked = 0, i, j, k, l;
    DWORD               Length;
    int                 rc;

    *Tried = 0;
    *Error = ERROR_SUCCESS;
    Buffer = (PUCHAR)HeapAlloc(GetProcessHeap(), 0, MAX_FILE);
    if (!Buffer) {
        *Error = ERROR_NOT_ENOUGH_MEMORY;
        return 0;
    }

    for (i = 0; i < Count; i++) {
        for (j = 0; j < Policies[i].count; j++) {

            /* a protector can be the one of several policies, and is slow to try */
            for (k = 0; k < *Tried && strcmp(Done[k], Policies[i].protector[j].id); k++)
                ;
            if (k < *Tried || *Tried == MAX_POLICIES)
                continue;

            StringCchPrintfW(Name, ARRAYSIZE(Name), L"%c:\\.fscrypt\\protectors\\%S", Drive,
                             Policies[i].protector[j].id);
            if (!ReadSmallFile(Name, Buffer, &Length) ||
                kf_parse_protector(Buffer, Length, &Protector) != KF_OK ||
                Protector.source == KF_SOURCE_RAW)
                continue;
            StringCchCopyA(Done[(*Tried)++], KF_MAX_ID + 1, Policies[i].protector[j].id);

            rc = kf_open_protector(&Protector, (const unsigned char *)Secret, strlen(Secret), Key);
            if (rc == KF_MEMORY)
                *Error = ERROR_NOT_ENOUGH_MEMORY;
            if (rc != KF_OK)
                continue;

            for (k = i; k < Count; k++) {
                for (l = 0; l < Policies[k].count && !Open[k]; l++) {
                    if (strcmp(Policies[k].protector[l].id, Protector.id))
                        continue;
                    ZeroMemory(&Request, sizeof(Request));
                    if (kf_open_policy(&Policies[k], l, Key, Request.Key, &Size) == KF_OK) {
                        Request.Command = EXT2_ENCRYPTION_KEY_ADD;
                        Request.KeySize = Size;
                        Length = Send(Drive, &Request);
                        if (Length == ERROR_SUCCESS) {
                            Open[k] = TRUE;
                            Unlocked++;
                        } else {
                            *Error = Length;
                        }
                    }
                    SecureZeroMemory(&Request, sizeof(Request));
                }
            }
            SecureZeroMemory(Key, sizeof(Key));
        }
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return Unlocked;
}

/* commands *******************************************************************/

/* ask the passphrase with the window of Windows, without the box to save it. The caller
   clears Secret */
BOOL
AskPassphrase(HWND Window, const WCHAR *Title, const WCHAR *Message, WCHAR *User, DWORD Error,
              char *Secret, int Max)
{
    CREDUI_INFOW    Info = { sizeof(Info) };
    WCHAR           Name[CREDUI_MAX_USERNAME_LENGTH + 1];
    WCHAR           Domain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1], Pass[CREDUI_MAX_PASSWORD_LENGTH + 1];
    BYTE            In[1024];
    DWORD           InSize = sizeof(In), NameSize = ARRAYSIZE(Name);
    DWORD           DomainSize = ARRAYSIZE(Domain), PassSize = ARRAYSIZE(Pass);
    ULONG           Package = 0, OutSize = 0;
    LPVOID          Out = NULL;
    BOOL            Good = FALSE;

    Info.hwndParent = Window;
    Info.pszCaptionText = Title;
    Info.pszMessageText = Message;
    if (!CredPackAuthenticationBufferW(CRED_PACK_GENERIC_CREDENTIALS, User, (LPWSTR)L"", In, &InSize))
        InSize = 0;

    if (CredUIPromptForWindowsCredentialsW(&Info, Error, &Package, InSize ? In : NULL, InSize,
                                           &Out, &OutSize, NULL, CREDUIWIN_GENERIC) != ERROR_SUCCESS)
        return FALSE;

    if (CredUnPackAuthenticationBufferW(CRED_PACK_GENERIC_CREDENTIALS, Out, OutSize, Name, &NameSize,
                                        Domain, &DomainSize, Pass, &PassSize) ||
        CredUnPackAuthenticationBufferW(0, Out, OutSize, Name, &NameSize,
                                        Domain, &DomainSize, Pass, &PassSize))
        Good = WideCharToMultiByte(CP_UTF8, 0, Pass, -1, Secret, Max, NULL, NULL) > 0;

    SecureZeroMemory(Pass, sizeof(Pass));
    if (Out) {
        SecureZeroMemory(Out, OutSize);
        CoTaskMemFree(Out);
    }
    return Good;
}

static void
Refresh(WCHAR Drive)
{
    WCHAR Root[] = L"X:\\";

    Root[0] = Drive;
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, Root, NULL);
}

/* the search of the key is slow on purpose: about a second, or more on a slower
   computer */
static IProgressDialog *
StartProgress(HWND Window, const WCHAR *Title)
{
    IProgressDialog *Progress = NULL;

    if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER,
                                   IID_IProgressDialog, (void **)&Progress))) {
        Progress->SetTitle(Title);
        Progress->SetLine(1, Text(T_CHECKING), FALSE, NULL);
        Progress->StartProgressDialog(Window, NULL, PROGDLG_MARQUEEPROGRESS | PROGDLG_NOCANCEL |
                                      PROGDLG_NOMINIMIZE, NULL);
    }
    return Progress;
}

static void
StopProgress(IProgressDialog *Progress)
{
    if (Progress) {
        Progress->StopProgressDialog();
        Progress->Release();
    }
}

static void
Unlock(HWND Window, WCHAR Drive)
{
    struct kf_policy   *Policies;
    BOOL                Open[MAX_POLICIES] = { 0 };
    char                Secret[4 * (CREDUI_MAX_PASSWORD_LENGTH + 1)];
    WCHAR               Message[512], User[] = L"X:";
    ULONG               Count, Unlocked = 0, Tried;
    DWORD               Error = ERROR_SUCCESS, Failure;
    IProgressDialog    *Progress;

    Policies = (struct kf_policy *)HeapAlloc(GetProcessHeap(), 0, MAX_POLICIES * sizeof(*Policies));
    if (!Policies)
        return;
    Count = ListLocked(Drive, Policies, MAX_POLICIES);
    if (!Count)
        Show(Window, Drive, T_NO_PASSPHRASE, 0, MB_ICONINFORMATION);

    User[0] = Drive;
    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_MESSAGE), Drive);
    while (Count && !Unlocked && AskPassphrase(Window, Text(T_UNLOCK), Message, User, Error,
                                               Secret, sizeof(Secret))) {

        Progress = StartProgress(Window, Text(T_UNLOCK));
        Unlocked = TryPassphrase(Drive, Policies, Open, Count, Secret, &Tried, &Failure);
        SecureZeroMemory(Secret, sizeof(Secret));
        StopProgress(Progress);

        if (!Tried) {
            Show(Window, Drive, T_NO_PASSPHRASE, 0, MB_ICONINFORMATION);
            break;
        }
        if (!Unlocked && Failure) {
            Show(Window, Drive, T_FAILED, Failure, MB_ICONERROR);
            break;
        }
        Error = ERROR_INVALID_PASSWORD;
    }
    SecureZeroMemory(Secret, sizeof(Secret));

    if (Unlocked) {
        Refresh(Drive);
        if (Unlocked < Count)
            Show(Window, Drive, T_REMAIN, Count - Unlocked, MB_ICONINFORMATION);
    }
    HeapFree(GetProcessHeap(), 0, Policies);
}

static void
Lock(HWND Window, WCHAR Drive)
{
    EXT2_ENCRYPTION_KEY Request = { 0 };
    DWORD               Error;

    Request.Command = EXT2_ENCRYPTION_KEY_REMOVE;
    Error = Send(Drive, &Request);
    Refresh(Drive);
    if (Error != ERROR_SUCCESS && Error != ERROR_NOT_FOUND)
        Show(Window, Drive, T_FAILED, Error, MB_ICONERROR);
    else if (Request.Busy)
        Show(Window, Drive, T_BUSY, Request.Busy, MB_ICONWARNING);
}

/* as Show, for a volume that may have no letter */
static int
ShowLuks(HWND Window, const WCHAR *Message, UINT Type)
{
    return MessageBoxW(Window, Message, Text(T_LUKS_UNLOCK), MB_SETFOREGROUND | Type);
}

static void
ShowLuksError(HWND Window, DWORD Error)
{
    WCHAR Message[512];

    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_FAILED), Error);
    ShowLuks(Window, Message, MB_OK | MB_ICONERROR);
}

void
RefreshDrives(DWORD Letters, LONG Event)
{
    WCHAR Root[] = L"X:\\";
    int   i;

    for (i = 0; i < 26; i++) {
        if (Letters & (1 << i)) {
            Root[0] = (WCHAR)(L'A' + i);
            SHChangeNotify(Event, SHCNF_PATHW, Root, NULL);
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, Root, NULL);
        }
    }
}

/* decrypted data of a volume that is still locked, for lv_open */
struct LVM_READER {
    ULONG                   Volume;
    const struct lk_volume *Header;
    const unsigned char    *Key;
};

static int
ReadDecrypted(void *Context, unsigned long long Offset, void *Data, size_t Size)
{
    const LVM_READER   *Reader = (const LVM_READER *)Context;
    ULONG               Volume = Reader->Volume;
    unsigned int        Sector = Reader->Header->sector_size;
    size_t              Skip = (size_t)(Offset % Sector);
    size_t              Whole = (Skip + Size + Sector - 1) / Sector * Sector;
    unsigned char      *Buffer;
    int                 Failed;

    Buffer = (unsigned char *)HeapAlloc(GetProcessHeap(), 0, Whole);
    if (!Buffer)
        return 1;
    Offset -= Skip;
    Failed = ReadLuks(&Volume, Reader->Header->offset + Offset, Buffer, Whole) ||
             lk_decrypt(Reader->Key, Reader->Header->key_size, Reader->Header->tweak + Offset / 512,
                        Sector, Buffer, Whole) != LK_OK;
    if (!Failed)
        CopyMemory(Data, Buffer + Skip, Size);
    SecureZeroMemory(Buffer, Whole);
    HeapFree(GetProcessHeap(), 0, Buffer);
    return Failed;
}

/* the volume has logical volumes: the ones with ext become drives. Request is the one that
   found it, State is unlocked if there is at least one, Skipped is for the others */
static DWORD
UnlockLvm(EXT2_LUKS *Request, const struct lk_volume *Header, ULONG *Skipped, BOOL *Hibernated)
{
    LVM_READER          Reader = { Request->Volume, Header, Request->Key };
    struct lv_group    *Group;
    EXT2_LUKS          *All = NULL;
    EXT2_LUKS_LV       *Lv;
    EXT2_LUKS_SEGMENT  *Segment;
    ULONG               More = 0, i;
    DWORD               Error = ERROR_SUCCESS;
    int                 rc;

    *Skipped = 0;
    Group = (struct lv_group *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Group));
    if (!Group)
        return ERROR_NOT_ENOUGH_MEMORY;
    rc = lv_open(ReadDecrypted, &Reader, Group);
    if (rc != LV_OK) {
        Error = rc == LV_MEMORY ? ERROR_NOT_ENOUGH_MEMORY : ERROR_FILE_CORRUPT;
    } else if (Group->volumes) {
        More = Group->volumes * sizeof(*Lv) + Group->segments * sizeof(*Segment);
        All = (EXT2_LUKS *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*All) + More);
        if (!All)
            Error = ERROR_NOT_ENOUGH_MEMORY;
    }
    if (All) {
        *All = *Request;
        All->Command = EXT2_LUKS_UNLOCK_LVM;
        All->Count = Group->volumes;
        All->Segments = Group->segments;
        Lv = (EXT2_LUKS_LV *)(All + 1);
        Segment = (EXT2_LUKS_SEGMENT *)(Lv + Group->volumes);
        for (i = 0; i < Group->volumes; i++) {
            CopyMemory(Lv[i].Id, Group->volume[i].id, sizeof(Lv[i].Id));
            Lv[i].Size = Group->volume[i].size;
            Lv[i].First = Group->volume[i].first;
            Lv[i].Count = Group->volume[i].count;
            Lv[i].Flags = Group->volume[i].read_only ? EXT2_LUKS_READ_ONLY : 0;
        }
        for (i = 0; i < Group->segments; i++) {
            Segment[i].Offset = Group->segment[i].offset;
            Segment[i].Size = Group->segment[i].size;
        }
        Error = SendLuks(All, 0, More);
        SecureZeroMemory(All->Key, sizeof(All->Key));
        Request->State = All->State;
        HeapFree(GetProcessHeap(), 0, All);
    }
    *Skipped = Group->skipped;
    *Hibernated = Group->hibernated;
    HeapFree(GetProcessHeap(), 0, Group);
    return Error;
}

/* encrypt.cpp, with the rights of an administrator */
static void
StartEncrypt(HWND Window, ULONG Volume)
{
    SHELLEXECUTEINFOW   Info = { sizeof(Info) };
    WCHAR               Program[MAX_PATH], Library[MAX_PATH], Arguments[MAX_PATH + 40];
    DWORD               Length = GetModuleFileNameW(g_Instance, Library, ARRAYSIZE(Library));

    if (!Length || Length >= ARRAYSIZE(Library) ||
        !GetSystemDirectoryW(Program, ARRAYSIZE(Program)) ||
        FAILED(StringCchCatW(Program, ARRAYSIZE(Program), L"\\rundll32.exe")))
        return;
    StringCchPrintfW(Arguments, ARRAYSIZE(Arguments), L"\"%s\",EncryptVolume %u", Library, Volume);
    Info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    Info.hwnd = Window;
    Info.lpVerb = L"runas";
    Info.lpFile = Program;
    Info.lpParameters = Arguments;
    Info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&Info) && GetLastError() != ERROR_CANCELLED)
        ShowLuksError(Window, GetLastError());
}

/* an encryption that was interrupted. Its record at the end of the volume can only be read by
   an administrator */
static BOOL
IsEncrypting(ULONG Volume, int Error)
{
    struct lk_disk  Disk = { 0 };
    int             State;

    if (Error != LK_UNSUPPORTED)
        return Error == LK_INVALID;
    Disk.read = ReadLuks;
    Disk.context = &Volume;
    Disk.sector = 512;
    return LuksState(Volume, &Disk.size) != EXT2_LUKS_NONE &&
           lk_convert_state(&Disk, LK_SHIFT, &State) == LK_OK && State == LK_CONVERT_BEGUN;
}

static void
UnlockLuks(HWND Window, ULONG Volume)
{
    static const WCHAR *const   Contents[] = { NULL, L"ext", L"XFS", L"ReiserFS", L"Btrfs",
                                               L"NTFS", L"LVM" };
    struct lk_volume           *Header;
    EXT2_LUKS                   Request = { 0 };
    WCHAR                       Name[160], Message[512];
    char                        Secret[4 * (CREDUI_MAX_PASSWORD_LENGTH + 1)];
    DWORD                       Error = ERROR_SUCCESS;
    IProgressDialog            *Progress;
    ULONG                       Skipped = 0;
    BOOL                        Hibernated = FALSE;
    int                         rc;

    Header = (struct lk_volume *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Header));
    if (!Header)
        return;
    rc = lk_open_header(ReadLuks, &Volume, Header);
    if (rc == LK_OK && !Header->slots)
        rc = LK_UNSUPPORTED;
    if (rc != LK_OK && IsEncrypting(Volume, rc)) {
        StartEncrypt(Window, Volume);
        HeapFree(GetProcessHeap(), 0, Header);
        return;
    }
    if (rc != LK_OK) {
        ShowLuks(Window, Text(rc == LK_UNSUPPORTED ? T_LUKS_CIPHER : T_LUKS_DAMAGED),
                 MB_OK | MB_ICONERROR);
        HeapFree(GetProcessHeap(), 0, Header);
        return;
    }

    DescribeLuks(Volume, Name, ARRAYSIZE(Name));
    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_LUKS_MESSAGE), Name);
    while (AskPassphrase(Window, Text(T_LUKS_UNLOCK), Message, Name, Error, Secret,
                         sizeof(Secret))) {

        Progress = StartProgress(Window, Text(T_LUKS_UNLOCK));
        rc = lk_open(ReadLuks, &Volume, Header, Secret, strlen(Secret), Request.Key);
        SecureZeroMemory(Secret, sizeof(Secret));
        Error = ERROR_SUCCESS;
        if (rc == LK_OK) {
            Request.Command = EXT2_LUKS_UNLOCK;
            Request.Volume = Volume;
            Request.Flags = Header->discard ? EXT2_LUKS_DISCARD : 0;
            Request.Offset = Header->offset;
            Request.Size = Header->size;
            Request.Tweak = Header->tweak;
            Request.SectorSize = Header->sector_size;
            Request.KeySize = Header->key_size;
            Error = SendKey(&Request);
            if (Error == ERROR_SUCCESS && Request.State != EXT2_LUKS_UNLOCKED &&
                Request.Content == EXT2_LUKS_CONTENT_LVM)
                Error = UnlockLvm(&Request, Header, &Skipped, &Hibernated);
            SecureZeroMemory(Request.Key, sizeof(Request.Key));
        }
        StopProgress(Progress);

        if (rc == LK_WRONG) {
            Error = ERROR_INVALID_PASSWORD;
            continue;
        }
        if (rc != LK_OK) {
            ShowLuksError(Window, rc == LK_MEMORY ? ERROR_NOT_ENOUGH_MEMORY : ERROR_READ_FAULT);
        } else if (Error != ERROR_SUCCESS) {
            ShowLuksError(Window, Error);
        } else if (Request.State != EXT2_LUKS_UNLOCKED &&
                   Request.Content == EXT2_LUKS_CONTENT_LVM) {
            ShowLuks(Window, Text(T_LVM_NONE), MB_OK | MB_ICONINFORMATION);
        } else if (Request.State != EXT2_LUKS_UNLOCKED) {
            StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_LUKS_CONTENT),
                             Request.Content && Request.Content < ARRAYSIZE(Contents) ?
                             Contents[Request.Content] : Text(T_LUKS_UNKNOWN));
            ShowLuks(Window, Message, MB_OK | MB_ICONINFORMATION);
        } else {
            RefreshDrives(VolumeLetters(Volume), SHCNE_DRIVEADD);
            if (Hibernated)
                ShowLuks(Window, Text(T_LVM_HIBERNATED), MB_OK | MB_ICONINFORMATION);
            if (Skipped) {
                StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_LVM_SKIPPED), Skipped);
                ShowLuks(Window, Message, MB_OK | MB_ICONINFORMATION);
            }
        }
        break;
    }
    SecureZeroMemory(Secret, sizeof(Secret));
    HeapFree(GetProcessHeap(), 0, Header);
}

static void
LockLuks(HWND Window, ULONG Volume)
{
    EXT2_LUKS   Request = { 0 };
    DWORD       Letters = VolumeLetters(Volume), Left, Error;

    Request.Command = EXT2_LUKS_LOCK;
    Request.Volume = Volume;
    Error = SendLuks(&Request, 0);
    if (Error == ERROR_SHARING_VIOLATION) {
        if (ShowLuks(Window, Text(T_LUKS_BUSY), MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
            return;
        Request.Flags = EXT2_LUKS_FORCE;
        Error = SendLuks(&Request, 0);
    }
    if (Error != ERROR_SUCCESS) {
        ShowLuksError(Window, Error);
    } else {
        Left = VolumeLetters(Volume);
        RefreshDrives(Letters & Left, SHCNE_UPDATEDIR);
        RefreshDrives(Letters & ~Left, SHCNE_DRIVEREMOVED);
    }
}

enum { C_UNLOCK, C_LOCK, C_LUKS_UNLOCK, C_LUKS_LOCK, C_LUKS_ENCRYPT };

struct ITEM {
    int     Action;
    ULONG   Volume;     /* of LUKS */
};

struct COMMAND {
    HWND    Window;
    WCHAR   Drive;
    ITEM    Item;
};

/* not in the thread of the Explorer, whose windows would stop */
static DWORD WINAPI
CommandThread(LPVOID Context)
{
    COMMAND Command = *(COMMAND *)Context;

    delete (COMMAND *)Context;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        switch (Command.Item.Action) {
        case C_UNLOCK:
            Unlock(Command.Window, Command.Drive);
            break;
        case C_LOCK:
            Lock(Command.Window, Command.Drive);
            break;
        case C_LUKS_UNLOCK:
            UnlockLuks(Command.Window, Command.Item.Volume);
            break;
        case C_LUKS_LOCK:
            LockLuks(Command.Window, Command.Item.Volume);
            break;
        case C_LUKS_ENCRYPT:
            StartEncrypt(Command.Window, Command.Item.Volume);
            break;
        }
        CoUninitialize();
    }
    InterlockedDecrement(&g_Count);
    FreeLibraryAndExitThread(g_Instance, 0);
}

/* menu ***********************************************************************/

static const char *const g_Verb[] = { "extunlock", "extlock", "extluksunlock", "extlukslock",
                                      "extluksencrypt" };

class ExtKeyMenu : public IShellExtInit, public IContextMenu
{
    LONG    m_References;
    BOOL    m_Computer;     /* for "This PC", not for drives */
    WCHAR   m_Drive;
    ITEM    m_Item[MAX_ITEMS];
    UINT    m_Count;

    /* the text is the one of the action, or more precise */
    BOOL Add(HMENU Menu, UINT Index, UINT First, UINT Last, int Action, ULONG Volume,
             const WCHAR *Name)
    {
        if (m_Count == MAX_ITEMS || First + m_Count > Last ||
            !InsertMenuW(Menu, Index, MF_BYPOSITION | MF_STRING, First + m_Count, Name))
            return FALSE;
        m_Item[m_Count].Action = Action;
        m_Item[m_Count++].Volume = Volume;
        return TRUE;
    }

    /* the LUKS volumes of all disks, with or without a letter: an entry if there is
       only one, or a list */
    void AddComputer(HMENU Menu, UINT Index, UINT First, UINT Last)
    {
        HMENU   List;
        WCHAR   Name[200], Volume[160];
        ULONG   States[MAX_VOLUMES + 1], Count = 0, i, State;

        for (i = 1; i <= MAX_VOLUMES; i++) {
            States[i] = LuksState(i, NULL);
            if (States[i] != EXT2_LUKS_NONE)
                Count++;
        }
        if (!Count)
            return;
        List = Count > 1 ? CreatePopupMenu() : Menu;
        if (!List)
            return;
        for (i = 1; i <= MAX_VOLUMES; i++) {
            State = States[i];
            if (State == EXT2_LUKS_NONE)
                continue;
            DescribeLuks(i, Volume, ARRAYSIZE(Volume));
            if (State == EXT2_LUKS_LOCKED && Count == 1)
                StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s...", Text(T_LUKS_UNLOCK));
            else if (State == EXT2_LUKS_LOCKED)
                StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s...", Volume);
            else
                StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s %s", Text(T_LUKS_LOCK), Volume);
            Add(List, Count == 1 ? Index : (UINT)-1, First, Last,
                State == EXT2_LUKS_LOCKED ? C_LUKS_UNLOCK : C_LUKS_LOCK, i, Name);
        }
        if (Count > 1 && (!m_Count || !InsertMenuW(Menu, Index, MF_BYPOSITION | MF_POPUP, (UINT_PTR)List,
                                     Text(T_LUKS_UNLOCK))))
            DestroyMenu(List);
    }

    static BOOL IsComputer(IDataObject *Data)
    {
        IShellItemArray    *Items;
        IShellItem         *Item;
        WCHAR              *Name;
        DWORD               Count;
        BOOL                Found = FALSE;

        if (FAILED(SHCreateShellItemArrayFromDataObject(Data, IID_IShellItemArray, (void **)&Items)))
            return FALSE;
        if (SUCCEEDED(Items->GetCount(&Count)) && Count == 1 && SUCCEEDED(Items->GetItemAt(0, &Item))) {
            if (SUCCEEDED(Item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &Name))) {
                Found = !lstrcmpiW(Name, COMPUTER);
                CoTaskMemFree(Name);
            }
            Item->Release();
        }
        Items->Release();
        return Found;
    }

public:
    ExtKeyMenu(BOOL Computer) : m_References(1), m_Computer(Computer), m_Drive(0), m_Count(0)
    {
        InterlockedIncrement(&g_Count);
    }
    virtual ~ExtKeyMenu() { InterlockedDecrement(&g_Count); }

    STDMETHODIMP QueryInterface(REFIID Id, void **Object)
    {
        if (Id == IID_IUnknown || Id == IID_IShellExtInit)
            *Object = static_cast<IShellExtInit *>(this);
        else if (Id == IID_IContextMenu)
            *Object = static_cast<IContextMenu *>(this);
        else {
            *Object = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_References); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG Left = InterlockedDecrement(&m_References);
        if (!Left)
            delete this;
        return Left;
    }

    STDMETHODIMP Initialize(PCIDLIST_ABSOLUTE, IDataObject *Data, HKEY)
    {
        FORMATETC   Format = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
        STGMEDIUM   Medium;
        WCHAR       Path[MAX_PATH];

        m_Drive = 0;
        if (!Data)
            return E_INVALIDARG;
        if (m_Computer)
            return IsComputer(Data) ? S_OK : E_INVALIDARG;
        if (FAILED(Data->GetData(&Format, &Medium)))
            return E_INVALIDARG;
        if (DragQueryFileW((HDROP)Medium.hGlobal, 0xffffffff, NULL, 0) == 1 &&
            DragQueryFileW((HDROP)Medium.hGlobal, 0, Path, ARRAYSIZE(Path)) == 3 &&
            Path[1] == L':' && Path[2] == L'\\')
            m_Drive = Path[0];
        ReleaseStgMedium(&Medium);
        return m_Drive ? S_OK : E_INVALIDARG;
    }

    STDMETHODIMP QueryContextMenu(HMENU Menu, UINT Index, UINT First, UINT Last, UINT Flags)
    {
        WCHAR   Name[64];
        ULONG   Volume, State;
        int     Keys;

        m_Count = 0;
        if ((Flags & CMF_DEFAULTONLY) || Last < First + 1)
            return S_OK;

        if (m_Computer) {
            AddComputer(Menu, Index, First, Last);
            return MAKE_HRESULT(SEVERITY_SUCCESS, 0, m_Count);
        }

        Volume = VolumeNumber(m_Drive);
        State = LuksState(Volume, NULL);
        if (State == EXT2_LUKS_LOCKED) {
            StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s...", Text(T_LUKS_UNLOCK));
            Add(Menu, Index, First, Last, C_LUKS_UNLOCK, Volume, Name);
            return MAKE_HRESULT(SEVERITY_SUCCESS, 0, m_Count);
        }

        /* nothing in the menu of other disks, or without encrypted directories. There can
           be some in a LUKS volume, that is then locked with them */
        Keys = CountKeys(m_Drive);
        if (Keys >= 0 && ListLocked(m_Drive, NULL, 1) &&
            Add(Menu, Index, First, Last, C_UNLOCK, 0, Text(T_UNLOCK)))
            Index++;
        if (State == EXT2_LUKS_UNLOCKED)
            Add(Menu, Index, First, Last, C_LUKS_LOCK, Volume, Text(T_LUKS_LOCK));
        else if (Keys > 0)
            Add(Menu, Index++, First, Last, C_LOCK, 0, Text(T_LOCK));
        /* only a volume that is a partition */
        if (State == EXT2_LUKS_NONE && Volume && IsExtDrive(m_Drive)) {
            StringCchPrintfW(Name, ARRAYSIZE(Name), L"%s...", Text(T_LUKS_ENCRYPT));
            Add(Menu, Index, First, Last, C_LUKS_ENCRYPT, Volume, Name);
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, m_Count);
    }

    STDMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO *Info)
    {
        COMMAND    *Command;
        HMODULE     Module;
        HANDLE      Thread;
        UINT        Id;

        if (!IS_INTRESOURCE(Info->lpVerb)) {
            for (Id = 0; Id < m_Count && lstrcmpiA(Info->lpVerb, g_Verb[m_Item[Id].Action]); Id++)
                ;
            if (Id == m_Count)
                return E_FAIL;
        } else {
            Id = LOWORD(Info->lpVerb);
        }
        if (Id >= m_Count)
            return E_INVALIDARG;

        Command = new (std::nothrow) COMMAND;
        if (!Command)
            return E_OUTOFMEMORY;
        Command->Window = Info->hwnd;
        Command->Drive = m_Drive;
        Command->Item = m_Item[Id];

        /* the library stays loaded until the end of the thread */
        InterlockedIncrement(&g_Count);
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)CommandThread, &Module)) {
            Thread = CreateThread(NULL, 0, CommandThread, Command, 0, NULL);
            if (Thread) {
                CloseHandle(Thread);
                return S_OK;
            }
            FreeLibrary(Module);
        }
        InterlockedDecrement(&g_Count);
        delete Command;
        return E_FAIL;
    }

    STDMETHODIMP GetCommandString(UINT_PTR Id, UINT Type, UINT *, CHAR *Name, UINT Max)
    {
        static const int Help[] = { T_HELP_UNLOCK, T_HELP_LOCK, T_HELP_LUKS_UNLOCK, T_HELP_LUKS_LOCK,
                                    T_HELP_LUKS_ENCRYPT };

        if (Id >= m_Count)
            return E_INVALIDARG;
        switch (Type) {
        case GCS_VERBW:
            return StringCchPrintfW((WCHAR *)Name, Max, L"%S", g_Verb[m_Item[Id].Action]);
        case GCS_VERBA:
            return StringCchCopyA(Name, Max, g_Verb[m_Item[Id].Action]);
        case GCS_HELPTEXTW:
            return StringCchCopyW((WCHAR *)Name, Max, Text(Help[m_Item[Id].Action]));
        }
        return E_NOTIMPL;
    }
};

class ExtKeyFactory : public IClassFactory
{
    BOOL    m_Computer;

public:
    ExtKeyFactory(BOOL Computer) : m_Computer(Computer) { }
    STDMETHODIMP QueryInterface(REFIID Id, void **Object)
    {
        *Object = (Id == IID_IUnknown || Id == IID_IClassFactory) ? this : NULL;
        return *Object ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }
    STDMETHODIMP CreateInstance(IUnknown *Outer, REFIID Id, void **Object)
    {
        ExtKeyMenu *Menu;
        HRESULT     Result;

        *Object = NULL;
        if (Outer)
            return CLASS_E_NOAGGREGATION;
        Menu = new (std::nothrow) ExtKeyMenu(m_Computer);
        if (!Menu)
            return E_OUTOFMEMORY;
        Result = Menu->QueryInterface(Id, Object);
        Menu->Release();
        return Result;
    }
    STDMETHODIMP LockServer(BOOL Lock)
    {
        if (Lock)
            InterlockedIncrement(&g_Count);
        else
            InterlockedDecrement(&g_Count);
        return S_OK;
    }
};

static ExtKeyFactory g_Factory(FALSE), g_FactoryComputer(TRUE);

/* exports ********************************************************************/

STDAPI
DllGetClassObject(REFCLSID Class, REFIID Id, void **Object)
{
    *Object = NULL;
    if (Class == CLSID_ExtKey)
        return g_Factory.QueryInterface(Id, Object);
    if (Class == CLSID_ExtKeyComputer)
        return g_FactoryComputer.QueryInterface(Id, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI
DllCanUnloadNow(void)
{
    return g_Count ? S_FALSE : S_OK;
}

#define KEY_CLASS       L"Software\\Classes\\CLSID\\" CLSID_TEXT
#define KEY_CLASS2      L"Software\\Classes\\CLSID\\" CLSID_TEXT2
#define KEY_MENU        L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\Ext2Fsd"
#define KEY_MENU2       L"Software\\Classes\\Folder\\shellex\\ContextMenuHandlers\\Ext2Fsd"

static LSTATUS
SetText(const WCHAR *Key, const WCHAR *Value, const WCHAR *Data)
{
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key, Value, REG_SZ, Data,
                           (lstrlenW(Data) + 1) * sizeof(WCHAR));
}

static LSTATUS
SetClass(const WCHAR *Key, const WCHAR *Path)
{
    WCHAR   Server[MAX_PATH];
    LSTATUS Error;

    StringCchPrintfW(Server, ARRAYSIZE(Server), L"%s\\InprocServer32", Key);
    Error = SetText(Key, NULL, L"Ext2Fsd encrypted folders and volumes");
    if (!Error)
        Error = SetText(Server, NULL, Path);
    if (!Error)
        Error = SetText(Server, L"ThreadingModel", L"Apartment");
    return Error;
}

STDAPI
DllRegisterServer(void)
{
    WCHAR   Path[MAX_PATH];
    DWORD   Length = GetModuleFileNameW(g_Instance, Path, ARRAYSIZE(Path));
    LSTATUS Error;

    if (!Length || Length >= ARRAYSIZE(Path))
        return E_FAIL;
    Error = SetClass(KEY_CLASS, Path);
    if (!Error)
        Error = SetClass(KEY_CLASS2, Path);
    if (!Error)
        Error = SetText(KEY_MENU, NULL, CLSID_TEXT);
    if (!Error)
        Error = SetText(KEY_MENU2, NULL, CLSID_TEXT2);
    return HRESULT_FROM_WIN32(Error);
}

STDAPI
DllUnregisterServer(void)
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_MENU);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_MENU2);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_CLASS);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_CLASS2);
    return S_OK;
}

BOOL WINAPI
DllMain(HINSTANCE Instance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH) {
        g_Instance = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}
