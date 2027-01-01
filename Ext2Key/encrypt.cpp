/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             encrypt.cpp
 * PURPOSE:          "Encrypt" in the menu of an ext2, ext3 or ext4 volume: encrypts it with
 *                   its files, where it is (LUKS2). This needs the rights of an
 *                   administrator, so rundll32.exe of Windows is started with them. The
 *                   passphrase is asked there and never written anywhere.
 */

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <wincred.h>
#include <stdio.h>
#include "extkey.h"
extern "C" {
#include "luksconv.h"
#include "luksdisk.h"
}

/* what cryptsetup would take for a computer of today: about a second */
#define KDF_TIME        4
#define KDF_MEMORY      262144
#define KDF_LANES       4

#define PASSES          3       /* Windows can mount the volume between two programs */
#define MAX_OUTPUT      1024
#define MAX_SECRET      (4 * (CREDUI_MAX_PASSWORD_LENGTH + 1))

enum { E_WARNING, E_ENTER, E_AGAIN, E_DIFFERENT, E_EMPTY, E_CONTINUE, E_CHECKING, E_SHRINKING,
       E_RUNNING, E_WAIT, E_DONE, E_STOPPED, E_BUSY, E_BITLOCKER, E_ALREADY, E_NOT_EXT,
       E_CHECK_FAILED, E_SHRINK_FAILED, E_NOTHING, E_BEGUN, E_CANCELLED, E_COUNT };

static const WCHAR *const g_Text[2][E_COUNT] = {
    { L"Encrypt %s with its files?\n\n- The volume can't be used until the end. This can "
      L"take hours for a large disk. If it is interrupted, also by a power cut, it can be "
      L"continued.\n- If the passphrase is lost, all files are lost. Nobody can find it "
      L"again.\n- Save important files on another disk first.\n- If Linux starts from this "
      L"volume, it will not start any more until it is set up for it.\n- On a SSD, old "
      L"copies of some files can remain in places that only the disk itself can reach.\n\n"
      L"Afterwards, the volume can be read with its passphrase here and under Linux "
      L"(LUKS2).",
      L"Choose the passphrase of %s. If it is lost, all files of this volume are lost.",
      L"Enter the same passphrase again for %s.",
      L"The two passphrases are not the same. Enter them again.",
      L"The passphrase can't be empty.",
      L"The encryption of %s was interrupted. Enter its passphrase to continue.",
      L"Checking the file system...",
      L"Making room for the header...",
      L"Encrypting the volume...",
      L"This step can't be stopped. Don't switch off the computer.",
      L"%s is encrypted. To use it, choose \"Unlock\" in its menu and enter the passphrase. "
      L"If Windows offers to format it, refuse: that would erase all files.",
      L"The encryption of %s is interrupted. No file is lost, but the volume can't be used "
      L"until it is finished: choose \"Unlock\" in its menu to continue. "
      L"If Windows offers to format it, refuse.",
      L"Files or windows of %s are still open. Close them, then try again.",
      L"%s can't be encrypted here: it uses BitLocker, or its disk is not a usual one. "
      L"Nothing was changed.",
      L"%s is already encrypted. Nothing was changed.",
      L"%s is not an ext2, ext3 or ext4 volume, or its LUKS header is damaged. Nothing was "
      L"changed.",
      L"%s was not encrypted: its file system could not be checked, or has errors. Check "
      L"and repair it, and close all files and windows of this drive.",
      L"%s was not encrypted: 32 MB have to be free at its end, and its file system could "
      L"not be made smaller. Free some space, then try again.",
      L"%s was not encrypted (error %u). Its files are still there.",
      L"The encryption of %s stopped (error %u). Don't format the volume: choose "
      L"\"Unlock\" in its menu to continue.",
      L"%s was not encrypted. Its files are still there." },
    { L"Chiffrer %s avec ses fichiers ?\n\n- Le volume est inutilisable jusqu'\x00e0 la "
      L"fin. Cela peut durer des heures pour un grand disque. En cas d'interruption, "
      L"m\x00eame par une coupure de courant, l'op\x00e9ration peut \x00eatre reprise.\n- "
      L"Si le mot de passe est perdu, tous les fichiers sont perdus. Personne ne peut le "
      L"retrouver.\n- Copiez d'abord les fichiers importants sur un autre disque.\n- Si "
      L"Linux d\x00e9marre sur ce volume, il ne d\x00e9marrera plus tant qu'il n'est pas "
      L"configur\x00e9 pour cela.\n- Sur un SSD, d'anciennes copies de certains fichiers "
      L"peuvent rester \x00e0 des endroits que seul le disque peut atteindre.\n\nEnsuite, "
      L"le volume se lit avec son mot de passe ici et sous Linux (LUKS2).",
      L"Choisissez le mot de passe de %s. S'il est perdu, tous les fichiers de ce volume "
      L"sont perdus.",
      L"Entrez encore une fois le m\x00eame mot de passe pour %s.",
      L"Les deux mots de passe sont diff\x00e9rents. Entrez-les \x00e0 nouveau.",
      L"Le mot de passe ne peut pas \x00eatre vide.",
      L"Le chiffrement de %s a \x00e9t\x00e9 interrompu. Entrez son mot de passe pour le "
      L"reprendre.",
      L"V\x00e9rification du syst\x00e8me de fichiers...",
      L"Lib\x00e9ration de la place pour l'en-t\x00eate...",
      L"Chiffrement du volume...",
      L"Cette \x00e9tape ne peut pas \x00eatre arr\x00eat\x00e9" L"e. N'\x00e9teignez pas "
      L"l'ordinateur.",
      L"%s est chiffr\x00e9. Pour l'utiliser, choisissez \x00ab D\x00e9verrouiller \x00bb "
      L"dans son menu et entrez le mot de passe. "
      L"Si Windows propose de le formater, refusez : tous les fichiers seraient effac\x00e9s.",
      L"Le chiffrement de %s est interrompu. Aucun fichier n'est perdu, mais le volume est "
      L"inutilisable jusqu'\x00e0 la fin : choisissez \x00ab D\x00e9verrouiller \x00bb "
      L"dans son menu pour reprendre. "
      L"Si Windows propose de le formater, refusez.",
      L"Des fichiers ou des fen\x00eatres de %s sont encore ouverts. Fermez-les, puis "
      L"r\x00e9" L"essayez.",
      L"%s ne peut pas \x00eatre chiffr\x00e9 ici : il utilise BitLocker, ou son disque "
      L"n'est pas d'un type habituel. Rien n'a chang\x00e9.",
      L"%s est d\x00e9j\x00e0 chiffr\x00e9. Rien n'a chang\x00e9.",
      L"%s n'est pas un volume ext2, ext3 ou ext4, ou son en-t\x00eate LUKS est "
      L"ab\x00eem\x00e9. Rien n'a chang\x00e9.",
      L"%s n'a pas \x00e9t\x00e9 chiffr\x00e9 : son syst\x00e8me de fichiers n'a pas pu "
      L"\x00eatre v\x00e9rifi\x00e9, ou contient des erreurs. V\x00e9rifiez-le et "
      L"r\x00e9parez-le, et fermez les fichiers et les fen\x00eatres de ce disque.",
      L"%s n'a pas \x00e9t\x00e9 chiffr\x00e9 : 32 Mo doivent \x00eatre libres \x00e0 la "
      L"fin, et son syst\x00e8me de fichiers n'a pas pu \x00eatre r\x00e9" L"duit. "
      L"Lib\x00e9rez de la place, puis r\x00e9" L"essayez.",
      L"%s n'a pas \x00e9t\x00e9 chiffr\x00e9 (erreur %u). Ses fichiers sont toujours "
      L"l\x00e0.",
      L"Le chiffrement de %s s'est arr\x00eat\x00e9 (erreur %u). Ne formatez pas le volume "
      L": choisissez \x00ab D\x00e9verrouiller \x00bb dans son menu pour reprendre.",
      L"%s n'a pas \x00e9t\x00e9 chiffr\x00e9. Ses fichiers sont toujours l\x00e0." }
};

static const WCHAR *
Text(int Id)
{
    return g_Text[PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH][Id];
}

struct ENCRYPT {
    HWND                    Window;         /* none: the one of rundll32.exe is hidden, in a corner */
    ULONG                   Volume;         /* N of \Device\HarddiskVolumeN */
    WCHAR                   Drive;          /* 0 if it has no letter */
    WCHAR                   Name[160];
    WCHAR                   Path[64];
    ULONGLONG               Size;
    IProgressDialog        *Progress;
    struct lk_volume_disk   Disk;
    char                    Output[MAX_OUTPUT];
};

static int
Show(ENCRYPT *e, int Id, UINT Type, DWORD Error = 0)
{
    WCHAR Message[1600];

    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(Id), e->Name, Error);
    return MessageBoxW(e->Window, Message, EncryptTitle(), MB_SETFOREGROUND | Type);
}

/* with what e2fsck or resize2fs said */
static void
ShowOutput(ENCRYPT *e, int Id)
{
    WCHAR Message[1600 + MAX_OUTPUT], Said[MAX_OUTPUT];

    if (!MultiByteToWideChar(CP_UTF8, 0, e->Output, -1, Said, ARRAYSIZE(Said)))
        Said[0] = 0;
    StringCchPrintfW(Message, ARRAYSIZE(Message), Text(Id), e->Name);
    StringCchCatW(Message, ARRAYSIZE(Message), L"\n\n");
    StringCchCatW(Message, ARRAYSIZE(Message), Said);
    MessageBoxW(e->Window, Message, EncryptTitle(), MB_SETFOREGROUND | MB_OK | MB_ICONERROR);
}

static void
CloseProgress(ENCRYPT *e)
{
    if (e->Progress) {
        e->Progress->StopProgressDialog();
        e->Progress->Release();
        e->Progress = NULL;
    }
}

static void
Step(ENCRYPT *e, int Id, BOOL CanStop)
{
    if (e->Progress) {
        e->Progress->SetLine(1, Text(Id), FALSE, NULL);
        e->Progress->SetLine(2, CanStop ? e->Name : Text(E_WAIT), FALSE, NULL);
    }
}

/* a program of e2fsprogs in the directory of Windows. Its exit code, or -1 */
static int
RunTool(ENCRYPT *e, const WCHAR *Tool, const WCHAR *Arguments)
{
    SECURITY_ATTRIBUTES     Inherit = { sizeof(Inherit), NULL, TRUE };
    STARTUPINFOW            Startup = { sizeof(Startup) };
    PROCESS_INFORMATION     Process;
    WCHAR                   System[MAX_PATH], Command[2 * MAX_PATH];
    HANDLE                  Read, Write, Null;
    char                    Part[256];
    DWORD                   Bytes, Length = 0, Code = (DWORD)-1, i;
    BOOL                    Started;

    e->Output[0] = 0;
    if (!GetSystemDirectoryW(System, ARRAYSIZE(System)) || !CreatePipe(&Read, &Write, &Inherit, 0))
        return -1;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    Null = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &Inherit,
                       OPEN_EXISTING, 0, NULL);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = Null;
    Startup.hStdOutput = Write;
    Startup.hStdError = Write;
    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\\%s\" %s", System, Tool, Arguments);
    Started = CreateProcessW(NULL, Command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL,
                             &Startup, &Process);
    CloseHandle(Write);
    CloseHandle(Null);
    if (!Started) {
        StringCchPrintfA(e->Output, ARRAYSIZE(e->Output), "%S\\%S (%lu)", System, Tool, GetLastError());
        CloseHandle(Read);
        return -1;
    }
    /* the end is what matters */
    while (ReadFile(Read, Part, sizeof(Part), &Bytes, NULL) && Bytes) {
        for (i = 0; i < Bytes; i++) {
            if (Part[i] == '\r' || !Part[i])
                continue;
            if (Length == MAX_OUTPUT - 1) {
                Length -= MAX_OUTPUT / 2;
                MoveMemory(e->Output, e->Output + MAX_OUTPUT / 2, Length);
            }
            e->Output[Length++] = Part[i];
        }
    }
    e->Output[Length] = 0;
    CloseHandle(Read);
    WaitForSingleObject(Process.hProcess, INFINITE);
    GetExitCodeProcess(Process.hProcess, &Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return (int)Code;
}

/* only repairs what is safe without a question */
static BOOL
Check(ENCRYPT *e)
{
    WCHAR   Arguments[32];
    int     rc;

    Step(e, E_CHECKING, FALSE);
    StringCchPrintfW(Arguments, ARRAYSIZE(Arguments), L"-f -p %c:", e->Drive);
    rc = RunTool(e, L"e2fsck.exe", Arguments);
    if (rc == 0 || rc == 1)
        return TRUE;
    CloseProgress(e);
    ShowOutput(e, E_CHECK_FAILED);
    return FALSE;
}

/* the file system leaves the end of the volume free. Everything of it stays usable if the
   encryption isn't done then */
static BOOL
Shrink(ENCRYPT *e)
{
    WCHAR       Arguments[64];
    ULONGLONG   Size = (e->Size - 2ULL * LK_SHIFT) & ~0xffffULL;
    const WCHAR *Force = L"";
    int         i;

    for (i = 0; i < PASSES; i++) {
        if (!Check(e))
            return FALSE;
        Step(e, E_SHRINKING, FALSE);
        StringCchPrintfW(Arguments, ARRAYSIZE(Arguments), L"%s%c: %I64uK", Force, e->Drive, Size / 1024);
        if (!RunTool(e, L"resize2fs.exe", Arguments))
            return Check(e);
        /* its first estimate asks for more free space than it needs */
        if (strstr(e->Output, "smaller than minimum"))
            Force = L"-f ";
        else if (!strstr(e->Output, "e2fsck -f"))
            break;
    }
    CloseProgress(e);
    ShowOutput(e, E_SHRINK_FAILED);
    return FALSE;
}

static int
Progress(void *Context, unsigned long long Done, unsigned long long Total)
{
    ENCRYPT *e = CONTAINING_RECORD(Context, ENCRYPT, Disk);

    if (!e->Progress)
        return 0;
    e->Progress->SetProgress64(Done, Total);
    return e->Progress->HasUserCancelled();
}

/* another program can still use the volume for a moment: the user decides how long to wait */
static DWORD
OpenVolume(ENCRYPT *e, BOOL Write)
{
    DWORD Error;

    while ((Error = lk_open_disk(&e->Disk, e->Path, Write)) == ERROR_ACCESS_DENIED && Write) {
        if (Show(e, E_BUSY, MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY)
            break;
    }
    if (Error)
        CloseProgress(e);
    if (Error == ERROR_NOT_SUPPORTED)
        Show(e, E_BITLOCKER, MB_OK | MB_ICONINFORMATION);
    else if (Error && (Error != ERROR_ACCESS_DENIED || !Write))
        Show(e, E_NOTHING, MB_OK | MB_ICONERROR, Error);
    return Error;
}

/* LK_CONVERT_NONE and others, or -1 after a message */
static int
QueryState(ENCRYPT *e)
{
    int State, rc;

    if (OpenVolume(e, FALSE))
        return -1;
    e->Size = e->Disk.disk.size;
    rc = lk_convert_state(&e->Disk.disk, LK_SHIFT, &State);
    lk_close_disk(&e->Disk);
    if (rc) {
        Show(e, E_NOTHING, MB_OK | MB_ICONERROR, rc == LK_IO ? ERROR_READ_FAULT : ERROR_NOT_SUPPORTED);
        return -1;
    }
    return State;
}

/* the volume is not in use after it. FALSE to ask the passphrase again */
static BOOL
Convert(ENCRYPT *e, int State, const char *Secret)
{
    struct lk_kdf   Kdf = { KDF_TIME, KDF_MEMORY, KDF_LANES };
    DWORD           Error = ERROR_SUCCESS;
    int             rc = LK_NOT_CLEAN, i;

    for (i = 0; i < PASSES && (rc == LK_NOT_CLEAN || rc == LK_TOO_LARGE); i++) {
        if (State == LK_CONVERT_NONE && !Shrink(e))
            return TRUE;
        if (State == LK_CONVERT_NONE && e->Progress && e->Progress->HasUserCancelled()) {
            CloseProgress(e);
            Show(e, E_CANCELLED, MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        if (OpenVolume(e, TRUE))
            return TRUE;
        Step(e, E_RUNNING, TRUE);
        e->Disk.disk.progress = Progress;
        rc = lk_convert(&e->Disk.disk, LK_SHIFT, &Kdf, Secret, strlen(Secret));
        Error = e->Disk.error;
        if (rc && rc != LK_WRONG && lk_convert_state(&e->Disk.disk, LK_SHIFT, &State))
            State = LK_CONVERT_BEGUN;
        lk_close_disk(&e->Disk);
    }
    CloseProgress(e);
    if (rc == LK_WRONG)
        return FALSE;
    if (!rc) {
        Show(e, E_DONE, MB_OK | MB_ICONINFORMATION);
    } else if (rc == LK_STOPPED) {
        Show(e, E_STOPPED, MB_OK | MB_ICONWARNING);
    } else {
        if (rc != LK_IO)
            Error = rc == LK_MEMORY ? ERROR_NOT_ENOUGH_MEMORY :
                    rc == LK_VERIFY ? ERROR_CRC : ERROR_NOT_SUPPORTED;
        Show(e, State == LK_CONVERT_NONE ? E_NOTHING : E_BEGUN, MB_OK | MB_ICONERROR, Error);
    }
    return TRUE;
}

/* TRUE if there is a passphrase in Secret, twice the same for a new one */
static BOOL
Ask(ENCRYPT *e, BOOL New, DWORD Error, char *Secret)
{
    char    Again[MAX_SECRET];
    WCHAR   Message[1024];
    BOOL    Good = FALSE;

    for (;;) {
        StringCchPrintfW(Message, ARRAYSIZE(Message), Text(New ? E_ENTER : E_CONTINUE), e->Name);
        if (!AskPassphrase(e->Window, EncryptTitle(), Message, e->Name, Error, Secret, MAX_SECRET))
            break;
        if (!Secret[0]) {
            Show(e, E_EMPTY, MB_OK | MB_ICONWARNING);
            continue;
        }
        if (!New) {
            Good = TRUE;
            break;
        }
        StringCchPrintfW(Message, ARRAYSIZE(Message), Text(E_AGAIN), e->Name);
        if (!AskPassphrase(e->Window, EncryptTitle(), Message, e->Name, 0, Again, sizeof(Again)))
            break;
        Good = !strcmp(Secret, Again);
        SecureZeroMemory(Again, sizeof(Again));
        if (Good)
            break;
        Show(e, E_DIFFERENT, MB_OK | MB_ICONWARNING);
    }
    SecureZeroMemory(Again, sizeof(Again));
    if (!Good)
        SecureZeroMemory(Secret, MAX_SECRET);
    return Good;
}

static void
Encrypt(ENCRYPT *e)
{
    char    Secret[MAX_SECRET];
    DWORD   Error = ERROR_SUCCESS;
    int     State = QueryState(e);
    BOOL    Done = FALSE;

    if (State < 0)
        return;
    if (State == LK_CONVERT_DONE) {
        Show(e, E_ALREADY, MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (State == LK_CONVERT_NONE) {
        /* a LUKS volume that can't be read isn't one of ours. The programs need a letter */
        if (!e->Drive || !IsExtDrive(e->Drive)) {
            Show(e, E_NOT_EXT, MB_OK | MB_ICONERROR);
            return;
        }
        if (Show(e, E_WARNING, MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
            return;
    }
    while (!Done && Ask(e, State == LK_CONVERT_NONE, Error, Secret)) {
        if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER,
                                       IID_IProgressDialog, (void **)&e->Progress))) {
            e->Progress->SetTitle(EncryptTitle());
            e->Progress->StartProgressDialog(e->Window, NULL, PROGDLG_NORMAL | PROGDLG_AUTOTIME, NULL);
        } else {
            e->Progress = NULL;
        }
        Done = Convert(e, State, Secret);
        SecureZeroMemory(Secret, sizeof(Secret));
        Error = ERROR_INVALID_PASSWORD;
    }
    SecureZeroMemory(Secret, sizeof(Secret));
}

/* rundll32.exe extkey.dll,EncryptVolume N */
extern "C" void CALLBACK
EncryptVolumeW(HWND, HINSTANCE, LPWSTR Arguments, int)
{
    ENCRYPT    *e;

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)))
        return;
    e = (ENCRYPT *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*e));
    if (e) {
        e->Volume = wcstoul(Arguments, NULL, 10);
        if (e->Volume) {
            e->Drive = VolumeLetter(e->Volume);
            DescribeLuks(e->Volume, e->Name, ARRAYSIZE(e->Name));
            StringCchPrintfW(e->Path, ARRAYSIZE(e->Path),
                             L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume%u", e->Volume);
            Encrypt(e);
            if (e->Drive)
                RefreshDrives(1 << (e->Drive - L'A'), SHCNE_UPDATEDIR);
        }
        HeapFree(GetProcessHeap(), 0, e);
    }
    CoUninitialize();
}
