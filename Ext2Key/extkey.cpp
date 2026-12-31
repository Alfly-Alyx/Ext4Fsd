/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             extkey.cpp
 * PURPOSE:          "Unlock" and "Lock" in the menu of a volume with encrypted
 *                   directories. The passphrase is asked with the window of Windows,
 *                   the key is made here and only given to the driver: neither is
 *                   ever written anywhere.
 */

#include <windows.h>
#include <winioctl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <strsafe.h>
#include <wincred.h>
#include <bcrypt.h>
#include <new>

typedef unsigned char __u8;
#ifndef IRP_MJ_MAXIMUM_FUNCTION
#define IRP_MJ_MAXIMUM_FUNCTION 0x1b
#endif
#include "../Ext4Fsd/include/common.h"
extern "C" {
#include "keyfile.h"
}

/* {6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F} */
static const GUID CLSID_ExtKey =
    { 0x6e1b2c94, 0x0f57, 0x4d0b, { 0x9c, 0x3e, 0x7a, 0x5d, 0x21, 0xc8, 0xb6, 0x4f } };
#define CLSID_TEXT  L"{6E1B2C94-0F57-4D0B-9C3E-7A5D21C8B64F}"

#define MAX_POLICIES    64
#define MAX_FILE        65536

/* missing in some versions of the headers */
#ifndef CRED_PACK_GENERIC_CREDENTIALS
#define CRED_PACK_GENERIC_CREDENTIALS 0x4
#endif

static HINSTANCE    g_Instance;
static LONG         g_Count;        /* objects and threads that use this library */

/* texts ********************************************************************/

enum { T_UNLOCK, T_LOCK, T_HELP_UNLOCK, T_HELP_LOCK, T_MESSAGE, T_CHECKING, T_REMAIN,
       T_NO_PASSPHRASE, T_BUSY, T_FAILED, T_COUNT };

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
      L"The operation failed (error %u). Nothing was changed on the disk." },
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
      L"L'op\x00e9ration a \x00e9" L"chou\x00e9 (erreur %u). Rien n'a chang\x00e9 sur le disque." }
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
static BOOL
AskPassphrase(HWND Window, WCHAR Drive, DWORD Error, char *Secret, int Max)
{
    CREDUI_INFOW    Info = { sizeof(Info) };
    WCHAR           Message[512], User[] = L"X:", Name[CREDUI_MAX_USERNAME_LENGTH + 1];
    WCHAR           Domain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1], Pass[CREDUI_MAX_PASSWORD_LENGTH + 1];
    BYTE            In[512];
    DWORD           InSize = sizeof(In), NameSize = ARRAYSIZE(Name);
    DWORD           DomainSize = ARRAYSIZE(Domain), PassSize = ARRAYSIZE(Pass);
    ULONG           Package = 0, OutSize = 0;
    LPVOID          Out = NULL;
    BOOL            Good = FALSE;

    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(T_MESSAGE), Drive);
    Info.hwndParent = Window;
    Info.pszCaptionText = Text(T_UNLOCK);
    Info.pszMessageText = Message;
    User[0] = Drive;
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

static void
Unlock(HWND Window, WCHAR Drive)
{
    struct kf_policy   *Policies;
    BOOL                Open[MAX_POLICIES] = { 0 };
    char                Secret[4 * (CREDUI_MAX_PASSWORD_LENGTH + 1)];
    ULONG               Count, Unlocked = 0, Tried;
    DWORD               Error = ERROR_SUCCESS, Failure;
    IProgressDialog    *Progress;

    Policies = (struct kf_policy *)HeapAlloc(GetProcessHeap(), 0, MAX_POLICIES * sizeof(*Policies));
    if (!Policies)
        return;
    Count = ListLocked(Drive, Policies, MAX_POLICIES);
    if (!Count)
        Show(Window, Drive, T_NO_PASSPHRASE, 0, MB_ICONINFORMATION);

    while (Count && !Unlocked && AskPassphrase(Window, Drive, Error, Secret, sizeof(Secret))) {

        /* fscrypt makes it take about a second, or more on a slower computer */
        Progress = NULL;
        if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER,
                                       IID_IProgressDialog, (void **)&Progress))) {
            Progress->SetTitle(Text(T_UNLOCK));
            Progress->SetLine(1, Text(T_CHECKING), FALSE, NULL);
            Progress->StartProgressDialog(Window, NULL, PROGDLG_MARQUEEPROGRESS | PROGDLG_NOCANCEL |
                                          PROGDLG_NOMINIMIZE, NULL);
        }
        Unlocked = TryPassphrase(Drive, Policies, Open, Count, Secret, &Tried, &Failure);
        SecureZeroMemory(Secret, sizeof(Secret));
        if (Progress) {
            Progress->StopProgressDialog();
            Progress->Release();
        }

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

struct COMMAND {
    HWND    Window;
    WCHAR   Drive;
    BOOL    Unlock;
};

/* not in the thread of the Explorer, whose windows would stop */
static DWORD WINAPI
CommandThread(LPVOID Context)
{
    COMMAND Command = *(COMMAND *)Context;

    delete (COMMAND *)Context;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        if (Command.Unlock)
            Unlock(Command.Window, Command.Drive);
        else
            Lock(Command.Window, Command.Drive);
        CoUninitialize();
    }
    InterlockedDecrement(&g_Count);
    FreeLibraryAndExitThread(g_Instance, 0);
}

/* menu ***********************************************************************/

class ExtKeyMenu : public IShellExtInit, public IContextMenu
{
    LONG    m_References;
    WCHAR   m_Drive;
    int     m_First;        /* what the first command does: 1 unlock, 0 lock */

public:
    ExtKeyMenu() : m_References(1), m_Drive(0), m_First(0) { InterlockedIncrement(&g_Count); }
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
        if (!Data || FAILED(Data->GetData(&Format, &Medium)))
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
        BOOL    CanUnlock;
        int     Keys;
        UINT    Used = 0;

        if ((Flags & CMF_DEFAULTONLY) || !m_Drive || Last < First + 1)
            return S_OK;

        /* nothing in the menu of other disks, or without encrypted directories */
        Keys = CountKeys(m_Drive);
        if (Keys < 0)
            return S_OK;
        CanUnlock = ListLocked(m_Drive, NULL, 1) != 0;

        m_First = CanUnlock;
        if (CanUnlock && InsertMenuW(Menu, Index, MF_BYPOSITION | MF_STRING, First + Used, Text(T_UNLOCK))) {
            Used++;
            Index++;
        }
        if (Keys && InsertMenuW(Menu, Index, MF_BYPOSITION | MF_STRING, First + Used, Text(T_LOCK)))
            Used++;
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, Used);
    }

    STDMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO *Info)
    {
        COMMAND    *Command;
        HMODULE     Module;
        HANDLE      Thread;
        UINT        Id;

        if (!IS_INTRESOURCE(Info->lpVerb)) {
            if (!lstrcmpiA(Info->lpVerb, "extunlock"))
                Id = !m_First;
            else if (!lstrcmpiA(Info->lpVerb, "extlock"))
                Id = m_First;
            else
                return E_FAIL;
        } else {
            Id = LOWORD(Info->lpVerb);
        }
        if (Id > 1)
            return E_INVALIDARG;

        Command = new (std::nothrow) COMMAND;
        if (!Command)
            return E_OUTOFMEMORY;
        Command->Window = Info->hwnd;
        Command->Drive = m_Drive;
        Command->Unlock = Id == 0 && m_First;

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
        BOOL IsUnlock = Id == 0 && m_First;

        if (Id > 1)
            return E_INVALIDARG;
        switch (Type) {
        case GCS_VERBW:
            return StringCchCopyW((WCHAR *)Name, Max, IsUnlock ? L"extunlock" : L"extlock");
        case GCS_VERBA:
            return StringCchCopyA(Name, Max, IsUnlock ? "extunlock" : "extlock");
        case GCS_HELPTEXTW:
            return StringCchCopyW((WCHAR *)Name, Max, Text(IsUnlock ? T_HELP_UNLOCK : T_HELP_LOCK));
        }
        return E_NOTIMPL;
    }
};

class ExtKeyFactory : public IClassFactory
{
public:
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
        Menu = new (std::nothrow) ExtKeyMenu;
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

static ExtKeyFactory g_Factory;

/* exports ********************************************************************/

STDAPI
DllGetClassObject(REFCLSID Class, REFIID Id, void **Object)
{
    *Object = NULL;
    return Class == CLSID_ExtKey ? g_Factory.QueryInterface(Id, Object) : CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI
DllCanUnloadNow(void)
{
    return g_Count ? S_FALSE : S_OK;
}

#define KEY_CLASS       L"Software\\Classes\\CLSID\\" CLSID_TEXT
#define KEY_MENU        L"Software\\Classes\\Drive\\shellex\\ContextMenuHandlers\\Ext2Fsd"

static LSTATUS
SetText(const WCHAR *Key, const WCHAR *Value, const WCHAR *Data)
{
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key, Value, REG_SZ, Data,
                           (lstrlenW(Data) + 1) * sizeof(WCHAR));
}

STDAPI
DllRegisterServer(void)
{
    WCHAR   Path[MAX_PATH];
    DWORD   Length = GetModuleFileNameW(g_Instance, Path, ARRAYSIZE(Path));
    LSTATUS Error;

    if (!Length || Length >= ARRAYSIZE(Path))
        return E_FAIL;
    Error = SetText(KEY_CLASS, NULL, L"Ext2Fsd encrypted folders");
    if (!Error)
        Error = SetText(KEY_CLASS L"\\InprocServer32", NULL, Path);
    if (!Error)
        Error = SetText(KEY_CLASS L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (!Error)
        Error = SetText(KEY_MENU, NULL, CLSID_TEXT);
    return HRESULT_FROM_WIN32(Error);
}

STDAPI
DllUnregisterServer(void)
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_MENU);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, KEY_CLASS);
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
