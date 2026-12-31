/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for Windows
 * FILE:             Ext2Defrag.c
 * PURPOSE:          Optimizes an ext2, ext3 or ext4 volume: defragments the
 *                   files of a hard disk, and trims a solid-state drive
 *
 * The driver does the work, with the same requests as for NTFS: this program
 * only decides what goes where. See Ext4Fsd\move.c for what happens to a file
 * if the machine stops in the middle.
 */

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

/* same as in Ext4Fsd\include\common.h, that needs other types too */
#define FSCTL_EXT2_TRIM_FREE_SPACE \
CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 3000, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _EXT2_TRIM_INPUT {
    LONGLONG    StartingLcn;
    LONGLONG    ClusterCount;
    LONGLONG    MinimumClusters;
} EXT2_TRIM_INPUT;

typedef struct _EXT2_TRIM_OUTPUT {
    LONGLONG    NextLcn;
    LONGLONG    TrimmedClusters;
} EXT2_TRIM_OUTPUT;

/* a file with fragments that are larger than this on average is good enough */
#define GOOD_FRAGMENT       (64ULL * 1024 * 1024)

/* the automatic maintenance does nothing if a smaller part of the data is in
   fragmented files, in percent */
#define AUTO_FRAGMENTED     10

/* and it trims a solid-state drive once a month, as Windows does */
#define AUTO_TRIM_DAYS      28

#define TASK_NAME           L"Ext2Fsd\\Optimize"
#define WINDOWS_TASK        L"\\Tasks\\Microsoft\\Windows\\Defrag\\ScheduledDefrag"

#define VOLFORMAT_KEY       L"SOFTWARE\\VolFormat"
#define CHECKERS_KEY        VOLFORMAT_KEY L"\\Checkers"
#define CHECKER_NAME        L"ext2/ext3/ext4"

/* one subkey for each volume */
#define SETTINGS_KEY        L"SOFTWARE\\Ext2Fsd\\Optimize"
#define SETTING_EXCLUDE     L"Exclude"
#define SETTING_LAST_TRIM   L"LastTrim"

/* how much is moved with one request */
#define MOVE_SIZE           (64UL * 1024 * 1024)

/* ext2 and ext3 put the blocks with the block numbers between the data. This is
   not worth moving a file. */
#define SMALL_GAP           3

/* contiguous blocks of a file, or free blocks (Vcn is not used) */
typedef struct _RUN {
    LONGLONG    Vcn;
    LONGLONG    Lcn;
    LONGLONG    Count;
} RUN;

typedef struct _RUNS {
    RUN        *Items;
    size_t      Count;
    size_t      Max;
} RUNS;

typedef struct _STATS {
    ULONGLONG   Files;
    ULONGLONG   Fragmented;
    ULONGLONG   Fragments;
    ULONGLONG   Blocks;
    ULONGLONG   FragmentedBlocks;
} STATS;

typedef enum _DISK_TYPE {
    DiskHard,
    DiskSolidState,
    DiskFlash,      /* probably */
    DiskUnknown
} DISK_TYPE;

typedef enum _ACTION {
    ActionBest,
    ActionAnalyze,
    ActionDefrag,
    ActionTrim
} ACTION;

static HANDLE           Volume;
static DWORD            BlockSize;
static ULONGLONG        TotalBlocks;
static ULONGLONG        FreeBlocks;
static RUNS             FreeRuns;       /* sorted by Lcn */
static LONGLONG         Released;       /* freed since the bitmap was read */
static BOOL             Verbose;
static volatile LONG    Stopping;

static ULONGLONG        MovedFiles;
static ULONGLONG        NoSpaceFiles;
static ULONGLONG        SkippedFiles;
static ULONGLONG        BusyFiles;
static ULONGLONG        FailedFiles;

/* System Volume Information has the files that keep the place of the metadata of
   BitLocker */
static const WCHAR *BootFolders[] = {
    L"boot", L"grub", L"grub2", L"extlinux", L"syslinux", L"lost+found",
    L"System Volume Information"
};

static BOOL WINAPI OnControl(DWORD Type)
{
    UNREFERENCED_PARAMETER(Type);
    InterlockedExchange(&Stopping, 1);
    return TRUE;
}

static void PrintError(const WCHAR *What, DWORD Error)
{
    WCHAR   Text[512];
    DWORD   n;

    n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, Error, 0, Text, ARRAYSIZE(Text), NULL);
    while (n && (Text[n - 1] == L'\r' || Text[n - 1] == L'\n')) {
        Text[--n] = 0;
    }
    fwprintf(stderr, L"%s: error %lu%s%s\n", What, Error, n ? L", " : L"",
             n ? Text : L"");
}

static BOOL AddRun(RUNS *Runs, LONGLONG Vcn, LONGLONG Lcn, LONGLONG Count)
{
    RUN    *Items, *Last;
    size_t  Max;

    if (Runs->Count) {
        Last = &Runs->Items[Runs->Count - 1];
        if (Last->Lcn + Last->Count == Lcn && Last->Vcn + Last->Count == Vcn) {
            Last->Count += Count;
            return TRUE;
        }
    }
    if (Runs->Count == Runs->Max) {
        Max = Runs->Max ? Runs->Max * 2 : 64;
        Items = realloc(Runs->Items, Max * sizeof(RUN));
        if (!Items) {
            return FALSE;
        }
        Runs->Items = Items;
        Runs->Max = Max;
    }
    Runs->Items[Runs->Count].Vcn = Vcn;
    Runs->Items[Runs->Count].Lcn = Lcn;
    Runs->Items[Runs->Count].Count = Count;
    Runs->Count++;
    return TRUE;
}

static void FreeRunList(RUNS *Runs)
{
    free(Runs->Items);
    ZeroMemory(Runs, sizeof(*Runs));
}

/* Find all the free space of the volume */
static DWORD LoadFreeRuns(void)
{
    static ULONGLONG            Buffer[(1024 * 1024 + 64) / sizeof(ULONGLONG)];
    VOLUME_BITMAP_BUFFER       *Bitmap = (VOLUME_BITMAP_BUFFER *)Buffer;
    STARTING_LCN_INPUT_BUFFER   Input;
    DWORD                       Bytes, Error;
    LONGLONG                    Bits, i, First, Lcn = 0;

    FreeRuns.Count = 0;
    FreeBlocks = 0;
    Released = 0;

    do {
        Input.StartingLcn.QuadPart = Lcn;
        Error = ERROR_SUCCESS;
        if (!DeviceIoControl(Volume, FSCTL_GET_VOLUME_BITMAP, &Input,
                             sizeof(Input), Bitmap, sizeof(Buffer), &Bytes,
                             NULL)) {
            Error = GetLastError();
            if (Error != ERROR_MORE_DATA) {
                return Error;
            }
        }
        TotalBlocks = Bitmap->StartingLcn.QuadPart + Bitmap->BitmapSize.QuadPart;
        Bits = (LONGLONG)(Bytes - FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer)) * 8;
        Bits = min(Bits, Bitmap->BitmapSize.QuadPart);
        if (Bits <= 0) {
            return ERROR_INVALID_DATA;
        }

        for (i = 0; i < Bits;) {
            if (!(i & 7) && Bitmap->Buffer[i / 8] == 0xFF) {
                i += 8;
                continue;
            }
            if (Bitmap->Buffer[i / 8] & (1 << (i & 7))) {
                i++;
                continue;
            }
            First = i;
            while (i < Bits) {
                if (!(i & 7) && Bitmap->Buffer[i / 8] == 0) {
                    i = min(i + 8, Bits);
                } else if (!(Bitmap->Buffer[i / 8] & (1 << (i & 7)))) {
                    i++;
                } else {
                    break;
                }
            }
            /* the block number is also used as Vcn, to merge the runs */
            if (!AddRun(&FreeRuns, Lcn + First, Lcn + First, i - First)) {
                return ERROR_NOT_ENOUGH_MEMORY;
            }
            FreeBlocks += i - First;
        }
        Lcn = Bitmap->StartingLcn.QuadPart + Bits;

    } while (Error == ERROR_MORE_DATA);

    return ERROR_SUCCESS;
}

/* Find where the data of a file is */
static DWORD LoadFileRuns(HANDLE File, RUNS *Runs)
{
    ULONGLONG                       Buffer[1024];
    RETRIEVAL_POINTERS_BUFFER      *Pointers = (RETRIEVAL_POINTERS_BUFFER *)Buffer;
    STARTING_VCN_INPUT_BUFFER       Input;
    LARGE_INTEGER                   Size;
    LONGLONG                        Vcn, Next, End;
    DWORD                           Bytes, i, Error;

    Runs->Count = 0;
    if (!GetFileSizeEx(File, &Size)) {
        return GetLastError();
    }
    End = (Size.QuadPart + BlockSize - 1) / BlockSize;

    Input.StartingVcn.QuadPart = 0;
    do {
        Error = ERROR_SUCCESS;
        if (!DeviceIoControl(File, FSCTL_GET_RETRIEVAL_POINTERS, &Input,
                             sizeof(Input), Pointers, sizeof(Buffer), &Bytes,
                             NULL)) {
            Error = GetLastError();
            if (Error == ERROR_HANDLE_EOF) {
                return ERROR_SUCCESS;
            }
            if (Error != ERROR_MORE_DATA) {
                return Error;
            }
        }
        Vcn = Pointers->StartingVcn.QuadPart;
        for (i = 0; i < Pointers->ExtentCount; i++) {
            Next = Pointers->Extents[i].NextVcn.QuadPart;
            /* there can be blocks after the end of the file */
            if (Pointers->Extents[i].Lcn.QuadPart != -1 && Vcn < End &&
                Next > Vcn &&
                !AddRun(Runs, Vcn, Pointers->Extents[i].Lcn.QuadPart,
                        min(Next, End) - Vcn)) {
                return ERROR_NOT_ENOUGH_MEMORY;
            }
            Vcn = Next;
        }
        if (Error == ERROR_MORE_DATA &&
            Vcn <= Input.StartingVcn.QuadPart) {
            return ERROR_INVALID_DATA;
        }
        Input.StartingVcn.QuadPart = Vcn;

    } while (Error == ERROR_MORE_DATA);

    return ERROR_SUCCESS;
}

static size_t CountFragments(const RUNS *Runs, LONGLONG *Blocks)
{
    LONGLONG    Gap, Total = 0;
    size_t      i, Count = 0;

    for (i = 0; i < Runs->Count; i++) {
        Total += Runs->Items[i].Count;
        if (i > 0) {
            Gap = Runs->Items[i].Lcn -
                  (Runs->Items[i - 1].Lcn + Runs->Items[i - 1].Count);
            if (Gap >= 0 && Gap <= SMALL_GAP) {
                continue;
            }
        }
        Count++;
    }
    *Blocks = Total;
    return Count;
}

static BOOL IsFragmented(size_t Fragments, LONGLONG Blocks)
{
    return Fragments > 1 &&
           (ULONGLONG)Blocks * BlockSize / Fragments < GOOD_FRAGMENT;
}

static int CompareCount(const void *a, const void *b)
{
    const RUN *x = a, *y = b;
    return (x->Count < y->Count) - (x->Count > y->Count);
}

static int CompareLcn(const void *a, const void *b)
{
    const RUN *x = a, *y = b;
    return (x->Lcn > y->Lcn) - (x->Lcn < y->Lcn);
}

/* Choose where to put a file: the smallest free space that is large enough, or
   the largest ones if this makes less fragments than now */
static DWORD ChooseTarget(LONGLONG Blocks, size_t Fragments, RUNS *Target)
{
    RUN        *Best = NULL, *Sorted;
    LONGLONG    Left;
    size_t      i;
    DWORD       Error = ERROR_SUCCESS;

    Target->Count = 0;
    for (i = 0; i < FreeRuns.Count; i++) {
        if (FreeRuns.Items[i].Count >= Blocks &&
            (!Best || FreeRuns.Items[i].Count < Best->Count)) {
            Best = &FreeRuns.Items[i];
        }
    }
    if (Best) {
        return AddRun(Target, 0, Best->Lcn, Blocks) ? ERROR_SUCCESS :
               ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!FreeRuns.Count) {
        return ERROR_DISK_FULL;
    }

    Sorted = malloc(FreeRuns.Count * sizeof(RUN));
    if (!Sorted) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    CopyMemory(Sorted, FreeRuns.Items, FreeRuns.Count * sizeof(RUN));
    qsort(Sorted, FreeRuns.Count, sizeof(RUN), CompareCount);

    for (i = 0, Left = Blocks; i < FreeRuns.Count && Left > 0; i++) {
        Sorted[i].Count = min(Sorted[i].Count, Left);
        Left -= Sorted[i].Count;
    }
    if (Left > 0 || i >= Fragments) {
        Error = ERROR_DISK_FULL;
    } else {
        qsort(Sorted, i, sizeof(RUN), CompareLcn);
        for (Fragments = 0; Fragments < i; Fragments++) {
            if (!AddRun(Target, -1 - (LONGLONG)Fragments, Sorted[Fragments].Lcn,
                        Sorted[Fragments].Count)) {
                Error = ERROR_NOT_ENOUGH_MEMORY;
                break;
            }
        }
    }
    free(Sorted);
    return Error;
}

/* These blocks are not free any more */
static void UseBlocks(LONGLONG Lcn, LONGLONG Count)
{
    size_t      i;
    LONGLONG    End = Lcn + Count, RunEnd;

    for (i = 0; i < FreeRuns.Count; i++) {
        RunEnd = FreeRuns.Items[i].Lcn + FreeRuns.Items[i].Count;
        if (Lcn < FreeRuns.Items[i].Lcn || End > RunEnd) {
            continue;
        }
        /* only keep the larger side, the other one is found again later */
        FreeRuns.Items[i].Count = Lcn - FreeRuns.Items[i].Lcn;
        if (FreeRuns.Items[i].Count < RunEnd - End) {
            FreeRuns.Items[i].Lcn = End;
            FreeRuns.Items[i].Count = RunEnd - End;
        }
        return;
    }
}

/* Move all the blocks of a file to the target */
static DWORD MoveBlocks(HANDLE File, const RUNS *Runs, const RUNS *Target)
{
    MOVE_FILE_DATA  Move;
    RUNS            Parts = {0};
    size_t          i = 0, t = 0;
    LONGLONG        Done = 0, Used = 0, Count;
    DWORD           Bytes, Error = ERROR_SUCCESS;

    /* split it, so that each part is contiguous in the file and in the target */
    while (i < Runs->Count && t < Target->Count) {
        Count = min(Runs->Items[i].Count - Done, Target->Items[t].Count - Used);
        if (!AddRun(&Parts, Runs->Items[i].Vcn + Done,
                    Target->Items[t].Lcn + Used, Count)) {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            goto out;
        }
        Done += Count;
        Used += Count;
        if (Done == Runs->Items[i].Count) {
            i++;
            Done = 0;
        }
        if (Used == Target->Items[t].Count) {
            t++;
            Used = 0;
        }
    }

    /* The driver puts the blocks that describe a file after what it moves, so
       start with the end: this place must not be needed by the next part. */
    for (i = Parts.Count; i > 0 && !Stopping; i--) {
        while (Parts.Items[i - 1].Count > 0 && !Stopping) {
            Count = min(Parts.Items[i - 1].Count, MOVE_SIZE / BlockSize);
            Parts.Items[i - 1].Count -= Count;
            Move.FileHandle = File;
            Move.StartingVcn.QuadPart = Parts.Items[i - 1].Vcn +
                                        Parts.Items[i - 1].Count;
            Move.StartingLcn.QuadPart = Parts.Items[i - 1].Lcn +
                                        Parts.Items[i - 1].Count;
            Move.ClusterCount = (DWORD)Count;
            if (!DeviceIoControl(Volume, FSCTL_MOVE_FILE, &Move, sizeof(Move),
                                 NULL, 0, &Bytes, NULL)) {
                Error = GetLastError();
                goto out;
            }
            Released += Count;
        }
    }

out:
    FreeRunList(&Parts);
    return Error;
}

/* Returns an error only if it is useless to continue with the other files */
static DWORD DefragFile(const WCHAR *Path, HANDLE File, RUNS *Runs,
                        size_t Fragments, LONGLONG Blocks)
{
    static RUNS Target;
    size_t      Before = Fragments, i;
    DWORD       Error = ERROR_SUCCESS;
    int         Tries;

    for (Tries = 0; Tries < 4 && !Stopping; Tries++) {

        Error = ChooseTarget(Blocks, Fragments, &Target);
        if (Released > 0 && (Error == ERROR_DISK_FULL || Target.Count > 1)) {
            /* the files that were moved before made some place */
            Error = LoadFreeRuns();
            if (Error) {
                PrintError(L"The free space can't be read", Error);
                return Error;
            }
            Error = ChooseTarget(Blocks, Fragments, &Target);
        }
        if (Error == ERROR_DISK_FULL) {
            NoSpaceFiles++;
            if (Verbose) {
                wprintf(L"  no better place: %s (%Iu fragments)\n", Path + 4,
                        Fragments);
            }
            return ERROR_SUCCESS;
        }
        if (Error) {
            PrintError(Path + 4, Error);
            return Error;
        }

        Error = MoveBlocks(File, Runs, &Target);
        if (!Error) {
            for (i = 0; i < Target.Count; i++) {
                UseBlocks(Target.Items[i].Lcn, Target.Items[i].Count);
            }
            break;
        }

        /* another program uses the volume too: look again at what it has */
        if (Error != ERROR_ACCESS_DENIED && Error != ERROR_INVALID_PARAMETER &&
            Error != ERROR_ALREADY_EXISTS && Error != ERROR_NOT_FOUND &&
            Error != ERROR_SHARING_VIOLATION && Error != ERROR_BUSY &&
            Error != ERROR_DISK_FULL) {
            break;
        }
        if (LoadFreeRuns() || LoadFileRuns(File, Runs)) {
            break;
        }
        Fragments = CountFragments(Runs, &Blocks);
        if (!IsFragmented(Fragments, Blocks)) {
            Error = ERROR_SUCCESS;
            break;
        }
    }

    if (Error == ERROR_INVALID_FUNCTION) {
        fwprintf(stderr, L"This version of the driver can't move files. "
                 L"Install a newer one.\n");
        return Error;
    }
    if (Error == ERROR_NOT_SUPPORTED) {
        SkippedFiles++;
        if (Verbose) {
            wprintf(L"  can't be moved: %s\n", Path + 4);
        }
        return ERROR_SUCCESS;
    }
    if (Error == ERROR_ACCESS_DENIED || Error == ERROR_SHARING_VIOLATION ||
        Error == ERROR_BUSY || Error == ERROR_DISK_FULL) {
        /* other programs took the free space each time, or use the file. This
           is not a failure, the file is moved the next time. */
        BusyFiles++;
        if (Verbose) {
            wprintf(L"  in use: %s (error %lu)\n", Path + 4, Error);
        }
        return ERROR_SUCCESS;
    }
    if (Error == ERROR_WRONG_DISK) {
        fwprintf(stderr, L"Another system has used this volume while Windows "
                 L"was hibernated or shut down\nwith fast startup. Restart "
                 L"Windows before you write anything to it.\n");
        return Error;
    }
    if (Error) {
        FailedFiles++;
        PrintError(Path + 4, Error);
        return (Error == ERROR_WRITE_PROTECT || Error == ERROR_NOT_READY ||
                Error == ERROR_NO_SUCH_DEVICE || Error == ERROR_FILE_INVALID ||
                Error == ERROR_WRONG_DISK || Error == ERROR_DISK_CORRUPT ||
                Error == ERROR_DEV_NOT_EXIST) ? Error : ERROR_SUCCESS;
    }

    if (!LoadFileRuns(File, Runs)) {
        Fragments = CountFragments(Runs, &Blocks);
        if (Fragments < Before) {
            MovedFiles++;
        }
        if (Verbose) {
            wprintf(L"  %Iu -> %Iu fragments: %s\n", Before, Fragments, Path + 4);
        }
    }
    return ERROR_SUCCESS;
}

static BOOL IsBootFolder(const WCHAR *Name)
{
    size_t i;

    for (i = 0; i < ARRAYSIZE(BootFolders); i++) {
        if (!_wcsicmp(Name, BootFolders[i])) {
            return TRUE;
        }
    }
    return FALSE;
}

/* Examine the files of a folder, and of the folders in it. They are only moved
   if Defrag is set. Path ends with a backslash, and has place for the names. */
static DWORD ScanFolder(WCHAR *Path, size_t Max, int Level, BOOL Defrag,
                        STATS *Stats)
{
    static RUNS         Runs;
    WIN32_FIND_DATAW   *Data;
    HANDLE              Find, File;
    LONGLONG            Blocks;
    size_t              Length = wcslen(Path), Fragments;
    DWORD               Error = ERROR_SUCCESS;

    Data = malloc(sizeof(*Data));
    if (!Data) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (Length + 2 > Max) {
        free(Data);
        return ERROR_SUCCESS;
    }
    wcscpy_s(Path + Length, Max - Length, L"*");
    Find = FindFirstFileW(Path, Data);
    Path[Length] = 0;
    if (Find == INVALID_HANDLE_VALUE) {
        Error = GetLastError();
        if (Error != ERROR_FILE_NOT_FOUND) {
            PrintError(Path + 4, Error);
        }
        free(Data);
        return Level ? ERROR_SUCCESS : Error;
    }

    do {
        if (!wcscmp(Data->cFileName, L".") || !wcscmp(Data->cFileName, L"..") ||
            (Data->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            Length + wcslen(Data->cFileName) + 2 > Max) {
            continue;
        }
        wcscpy_s(Path + Length, Max - Length, Data->cFileName);

        if (Data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            /* a boot loader can need its files to stay in the same place */
            if (Level || !IsBootFolder(Data->cFileName)) {
                wcscat_s(Path, Max, L"\\");
                Error = ScanFolder(Path, Max, Level + 1, Defrag, Stats);
            }
            Path[Length] = 0;
            continue;
        }

        File = CreateFileW(Path, FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (File != INVALID_HANDLE_VALUE) {
            if (!LoadFileRuns(File, &Runs) && Runs.Count) {
                Fragments = CountFragments(&Runs, &Blocks);
                Stats->Files++;
                Stats->Fragments += Fragments;
                Stats->Blocks += Blocks;
                if (IsFragmented(Fragments, Blocks)) {
                    Stats->Fragmented++;
                    Stats->FragmentedBlocks += Blocks;
                    if (Defrag) {
                        Error = DefragFile(Path, File, &Runs, Fragments, Blocks);
                    } else if (Verbose) {
                        wprintf(L"  %Iu fragments: %s\n", Fragments, Path + 4);
                    }
                }
            }
            CloseHandle(File);
        }
        Path[Length] = 0;

    } while (!Error && !Stopping && FindNextFileW(Find, Data));

    FindClose(Find);
    free(Data);
    return Error;
}

/* Examine the whole volume, and show the result */
static DWORD ScanVolume(WCHAR Letter, const WCHAR *Title, BOOL Defrag,
                        ULONGLONG *Percent)
{
    static WCHAR    Path[32768];
    STATS           Stats = {0};
    ULONGLONG       Largest = 0;
    DWORD           Error;
    size_t          i;

    Error = LoadFreeRuns();
    if (Error == ERROR_INVALID_FUNCTION || Error == ERROR_NOT_SUPPORTED) {
        fwprintf(stderr, L"This version of the driver can't move files. "
                 L"Install a newer one.\n");
        return Error;
    }
    if (Error) {
        PrintError(L"The free space can't be read", Error);
        return Error;
    }

    wprintf(L"%s\n", Title);
    swprintf_s(Path, ARRAYSIZE(Path), L"\\\\?\\%c:\\", Letter);
    Error = ScanFolder(Path, ARRAYSIZE(Path), 0, Defrag, &Stats);
    if (Error || Defrag || Stopping) {
        return Error;
    }

    if (Percent) {
        *Percent = Stats.Blocks ? Stats.FragmentedBlocks * 100 / Stats.Blocks : 0;
    }
    for (i = 0; i < FreeRuns.Count; i++) {
        Largest = max(Largest, (ULONGLONG)FreeRuns.Items[i].Count);
    }
    wprintf(L"  Volume size:          %I64u MB, %I64u MB free\n",
            TotalBlocks * BlockSize >> 20, FreeBlocks * BlockSize >> 20);
    wprintf(L"  Largest free space:   %I64u MB\n", Largest * BlockSize >> 20);
    wprintf(L"  Files with data:      %I64u\n", Stats.Files);
    wprintf(L"  Fragmented files:     %I64u\n", Stats.Fragmented);
    wprintf(L"  Fragments per file:   %.2f\n\n",
            Stats.Files ? (double)Stats.Fragments / (double)Stats.Files : 0.0);
    return ERROR_SUCCESS;
}

/* Settings of a volume. Its name is the same after a restart. */
static BOOL GetSettingsKey(WCHAR Letter, WCHAR *Key, size_t Max)
{
    WCHAR   Root[] = L"?:\\", Name[MAX_PATH], *Start, *End;

    Root[0] = Letter;
    if (!GetVolumeNameForVolumeMountPointW(Root, Name, ARRAYSIZE(Name)) ||
        (Start = wcschr(Name, L'{')) == NULL ||
        (End = wcschr(Start, L'}')) == NULL) {
        return FALSE;
    }
    End[1] = 0;
    swprintf_s(Key, Max, L"%s\\%s", SETTINGS_KEY, Start);
    return TRUE;
}

static ULONGLONG GetSetting(WCHAR Letter, const WCHAR *Value)
{
    WCHAR       Key[MAX_PATH];
    ULONGLONG   Data = 0;
    DWORD       Size = sizeof(Data);

    if (!GetSettingsKey(Letter, Key, ARRAYSIZE(Key)) ||
        RegGetValueW(HKEY_LOCAL_MACHINE, Key, Value, RRF_RT_REG_QWORD, NULL,
                     &Data, &Size)) {
        return 0;
    }
    return Data;
}

static DWORD SetSetting(WCHAR Letter, const WCHAR *Value, ULONGLONG Data)
{
    WCHAR   Key[MAX_PATH];

    if (!GetSettingsKey(Letter, Key, ARRAYSIZE(Key))) {
        return ERROR_NOT_FOUND;
    }
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key, Value, REG_QWORD, &Data,
                           sizeof(Data));
}

static ULONGLONG GetTime(void)
{
    ULARGE_INTEGER  Time;
    FILETIME        Now;

    GetSystemTimeAsFileTime(&Now);
    Time.LowPart = Now.dwLowDateTime;
    Time.HighPart = Now.dwHighDateTime;
    return Time.QuadPart;
}

/* Tell a solid-state drive which blocks are free */
static DWORD TrimVolume(void)
{
    EXT2_TRIM_INPUT     Input = {0};
    EXT2_TRIM_OUTPUT    Output;
    ULONGLONG           Trimmed = 0;
    DWORD               Bytes, Error;

    /* this also gives the size */
    Error = LoadFreeRuns();
    if (Error) {
        PrintError(L"The free space can't be read", Error);
        return Error;
    }

    wprintf(L"Trimming the free space of a solid-state drive...\n");
    while (Input.StartingLcn < (LONGLONG)TotalBlocks && !Stopping) {
        Input.ClusterCount = TotalBlocks - Input.StartingLcn;
        if (!DeviceIoControl(Volume, FSCTL_EXT2_TRIM_FREE_SPACE, &Input,
                             sizeof(Input), &Output, sizeof(Output), &Bytes,
                             NULL)) {
            Error = GetLastError();
            break;
        }
        if (Output.NextLcn <= Input.StartingLcn) {
            Error = ERROR_INVALID_DATA;
            break;
        }
        Input.StartingLcn = Output.NextLcn;
        Trimmed += Output.TrimmedClusters;
    }

    switch (Error) {
    case ERROR_SUCCESS:
        wprintf(L"  TRIM requested for %I64u MB of free space\n\n", Trimmed * BlockSize >> 20);
        break;
    case ERROR_NOT_SUPPORTED:
        fwprintf(stderr, L"This drive does not support TRIM, or TRIM is "
                 L"disabled in Windows.\nNothing was changed.\n");
        break;
    case ERROR_JOURNAL_NOT_ACTIVE:
        fwprintf(stderr, L"This volume has no journal. After a power failure "
                 L"it could be wrong about\nwhich blocks are free, and a trim "
                 L"would destroy files. Nothing was changed.\n");
        break;
    case ERROR_DISK_CORRUPT:
        fwprintf(stderr, L"The volume has errors, check it with e2fsck "
                 L"first.\n");
        break;
    case ERROR_INVALID_FUNCTION:
        fwprintf(stderr, L"This version of the driver can't trim a volume. "
                 L"Install a newer one.\n");
        break;
    default:
        PrintError(L"The volume can't be trimmed", Error);
        break;
    }
    return Error;
}

/* Solid-state drives read fragments as fast as the rest, and wear out when they
   are written */
static DISK_TYPE GetDiskType(HANDLE Handle, BOOL *CanTrim)
{
    STORAGE_PROPERTY_QUERY          Query = {0};
    DEVICE_SEEK_PENALTY_DESCRIPTOR  Seek = {0};
    DEVICE_TRIM_DESCRIPTOR          Trim = {0};
    STORAGE_DEVICE_DESCRIPTOR       Device = {0};
    STORAGE_DEVICE_NUMBER           Number = {0};
    WCHAR                           Name[64];
    HANDLE                          Disk = INVALID_HANDLE_VALUE;
    DWORD                           Bytes;
    DISK_TYPE                       Result = DiskUnknown;

    if (DeviceIoControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0,
                        &Number, sizeof(Number), &Bytes, NULL)) {
        swprintf_s(Name, ARRAYSIZE(Name), L"\\\\.\\PhysicalDrive%lu",
                   Number.DeviceNumber);
        Disk = CreateFileW(Name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    }
    if (Disk != INVALID_HANDLE_VALUE) {
        Handle = Disk;
    }

    Query.QueryType = PropertyStandardQuery;
    Query.PropertyId = StorageDeviceTrimProperty;
    *CanTrim = DeviceIoControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Query,
                               sizeof(Query), &Trim, sizeof(Trim), &Bytes,
                               NULL) &&
               Bytes >= sizeof(Trim) && Trim.TrimEnabled;

    Query.PropertyId = StorageDeviceSeekPenaltyProperty;
    if (DeviceIoControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Query,
                        sizeof(Query), &Seek, sizeof(Seek), &Bytes, NULL) &&
        Bytes >= sizeof(Seek)) {
        Result = Seek.IncursSeekPenalty ? DiskHard : DiskSolidState;
        goto out;
    }
    if (*CanTrim) {
        Result = DiskSolidState;
        goto out;
    }

    /* memory cards and USB keys don't tell what they are */
    Query.PropertyId = StorageDeviceProperty;
    if (DeviceIoControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Query,
                        sizeof(Query), &Device, sizeof(Device), &Bytes, NULL) &&
        (Device.RemovableMedia || Device.BusType == BusTypeSd ||
         Device.BusType == BusTypeMmc || Device.BusType == BusTypeNvme)) {
        Result = DiskFlash;
    }

out:
    if (Disk != INVALID_HANDLE_VALUE) {
        CloseHandle(Disk);
    }
    return Result;
}

/* Only one program at a time optimizes a disk: the automatic maintenance can
   start while the user does the same, and other volumes can be on this disk.
   The names of the mutexes are shared with VolFormat and with the tools of
   other drivers: don't change them. */

#define MAX_LOCKS   32

typedef struct _DISK_LOCK {
    DWORD   Count;
    HANDLE  Mutex[MAX_LOCKS];
} DISK_LOCK;

static void UnlockDisks(DISK_LOCK *Lock)
{
    while (Lock->Count) {
        Lock->Count--;
        ReleaseMutex(Lock->Mutex[Lock->Count]);
        CloseHandle(Lock->Mutex[Lock->Count]);
    }
}

static DWORD LockName(const WCHAR *Name, DISK_LOCK *Lock)
{
    HANDLE  Mutex;
    DWORD   Wait;

    if (Lock->Count == MAX_LOCKS) {
        return ERROR_MORE_DATA;
    }

    Mutex = CreateMutexW(NULL, FALSE, Name);
    if (!Mutex) {
        /* access is denied if another account has created it */
        Wait = GetLastError();
        return Wait == ERROR_ACCESS_DENIED ? ERROR_BUSY : Wait;
    }
    Wait = WaitForSingleObject(Mutex, 0);
    if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) {
        Wait = Wait == WAIT_TIMEOUT ? ERROR_BUSY : GetLastError();
        CloseHandle(Mutex);
        return Wait;
    }
    Lock->Mutex[Lock->Count++] = Mutex;
    return ERROR_SUCCESS;
}

static DWORD LockDisks(HANDLE Handle, DISK_LOCK *Lock)
{
    union {
        VOLUME_DISK_EXTENTS Extents;
        BYTE                Space[sizeof(VOLUME_DISK_EXTENTS) +
                                  MAX_LOCKS * sizeof(DISK_EXTENT)];
    } Disks;
    WCHAR   Name[64];
    DWORD   Bytes, Error, Last = 0, Number, i;

    Lock->Count = 0;
    if (!DeviceIoControl(Handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                         &Disks, sizeof(Disks), &Bytes, NULL)) {
        Error = GetLastError();
        if (Error == ERROR_MORE_DATA) {
            return Error;
        }
        Disks.Extents.NumberOfDiskExtents = 0;
    }

    /* some volumes, such as those of VeraCrypt, don't tell their disk */
    if (!Disks.Extents.NumberOfDiskExtents) {
        return LockName(L"Global\\VolFormatOptimize-NoDisk", Lock);
    }

    /* in ascending order, so that two programs can't wait for each other */
    for (;;) {
        Number = MAXDWORD;
        for (i = 0; i < Disks.Extents.NumberOfDiskExtents; i++) {
            DWORD Disk = Disks.Extents.Extents[i].DiskNumber;
            if ((!Lock->Count || Disk > Last) && Disk < Number) {
                Number = Disk;
            }
        }
        if (Number == MAXDWORD) {
            return Lock->Count ? ERROR_SUCCESS : ERROR_INVALID_DATA;
        }

        swprintf_s(Name, ARRAYSIZE(Name), L"Global\\VolFormatOptimize-Disk%lu",
                   Number);
        Error = LockName(Name, Lock);
        if (Error) {
            UnlockDisks(Lock);
            return Error;
        }
        Last = Number;
    }
}

static void EnablePrivilege(void)
{
    TOKEN_PRIVILEGES    Privileges = {0};
    HANDLE              Token;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token)) {
        Privileges.PrivilegeCount = 1;
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(NULL, L"SeManageVolumePrivilege",
                                  &Privileges.Privileges[0].Luid)) {
            AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
        }
        CloseHandle(Token);
    }
}

/* The driver can write without a journal, and to a volume with errors. This is
   not something to do without being asked. */
static BOOL IsSafeForAuto(void)
{
    static ULONGLONG    Buffer[4096 / sizeof(ULONGLONG)];
    const BYTE         *Super = (const BYTE *)Buffer + 1024;
    DWORD               Bytes;

    return ReadFile(Volume, Buffer, sizeof(Buffer), &Bytes, NULL) &&
           Bytes == sizeof(Buffer) &&
           Super[0x38] == 0x53 && Super[0x39] == 0xEF &&
           !(Super[0x3A] & 2) &&    /* s_state: errors */
           (Super[0x5C] & 4);       /* s_feature_compat: has a journal */
}

/* Returns the exit code of the program */
static int OptimizeVolume(WCHAR Letter, ACTION Action, BOOL Auto)
{
    WCHAR       Root[] = L"?:\\", Device[] = L"\\\\.\\?:";
    WCHAR       System[MAX_PATH];
    DWORD       Sectors, Bytes, Free, Total, Error;
    ULONGLONG   Percent = 0, Now, Last;
    BOOL        CanTrim = FALSE, Best = (Action == ActionBest);
    DISK_TYPE   Type;
    DISK_LOCK   Lock = {0};
    int         Result = 1;

    Root[0] = Letter;
    Device[4] = Letter;
    MovedFiles = NoSpaceFiles = SkippedFiles = BusyFiles = FailedFiles = 0;

    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, System,
                               ARRAYSIZE(System)) ||
        !GetDiskFreeSpaceW(Root, &Sectors, &Bytes, &Free, &Total)) {
        Error = GetLastError();
        if (!Auto) {
            PrintError(Root, Error);
        }
        return Auto ? 0 : 1;
    }
    if (_wcsnicmp(System, L"EXT", 3)) {
        if (!Auto) {
            fwprintf(stderr, L"%s is a %s volume. Use defrag.exe for it.\n",
                     Root, System);
        }
        return Auto ? 0 : 1;
    }
    BlockSize = Sectors * Bytes;

    Volume = CreateFileW(Device, GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (Volume == INVALID_HANDLE_VALUE) {
        PrintError(Device, GetLastError());
        return 1;
    }

    Type = GetDiskType(Volume, &CanTrim);

    if (Auto) {
        wprintf(L"%s\n", Root);
        if (GetSetting(Letter, SETTING_EXCLUDE)) {
            wprintf(L"Skipped: excluded by the user.\n\n");
            Result = 0;
            goto out;
        }
        if (Type != DiskHard && !(Type == DiskSolidState && CanTrim)) {
            wprintf(L"Nothing to do for this type of disk.\n\n");
            Result = 0;
            goto out;
        }
        if (!IsSafeForAuto()) {
            wprintf(L"Skipped: the volume has no journal, or has errors.\n\n");
            Result = 0;
            goto out;
        }
    }

    if (Action == ActionBest) {
        if (Type == DiskHard || Type == DiskUnknown) {
            Action = ActionDefrag;
        } else if (CanTrim) {
            Action = ActionTrim;
        } else {
            wprintf(L"This is %s, without TRIM.\nTo defragment it would not "
                    L"make it faster, and would wear it out. Nothing was "
                    L"changed.\n", Type == DiskFlash ?
                    L"probably flash memory" : L"a solid-state drive");
            Result = 0;
            goto out;
        }
    }

    if (Action != ActionAnalyze) {
        Error = LockDisks(Volume, &Lock);
        if (Error && Error != ERROR_BUSY) {
            wprintf(L"The disk can't be reserved (error %lu). Nothing was "
                    L"changed.\n\n", Error);
            goto out;
        }
        if (Error) {
            wprintf(L"This disk is already being optimized. Nothing was "
                    L"changed.\n\n");
            Result = Auto ? 0 : 1;
            goto out;
        }
    }

    if (Action == ActionTrim) {
        if (Auto) {
            Now = GetTime();
            Last = GetSetting(Letter, SETTING_LAST_TRIM);
            if (Last <= Now &&
                Now - Last < AUTO_TRIM_DAYS * 24 * 3600 * 10000000ULL) {
                wprintf(L"Already trimmed this month.\n\n");
                Result = 0;
                goto out;
            }
        }
        Error = TrimVolume();
        if (!Error && !Stopping) {
            SetSetting(Letter, SETTING_LAST_TRIM, GetTime());
        }
        /* it's not a failure if the user has disabled TRIM, unless they ask
           for a trim */
        Result = (Error && !(Best && Error == ERROR_NOT_SUPPORTED) &&
                  !(Auto && Error == ERROR_JOURNAL_NOT_ACTIVE));
        goto out;
    }

    Error = ScanVolume(Letter, Action == ActionAnalyze ? L"Analysis:" :
                       L"Before:", FALSE, &Percent);
    if (!Error && Auto && Percent < AUTO_FRAGMENTED) {
        wprintf(L"It is not necessary to defragment this volume.\n\n");
    } else if (!Error && Action == ActionDefrag && !Stopping) {
        Error = ScanVolume(Letter, L"Moving the files...", TRUE, NULL);
        wprintf(L"  %I64u files defragmented", MovedFiles);
        if (NoSpaceFiles) {
            wprintf(L", %I64u without enough contiguous free space",
                    NoSpaceFiles);
        }
        if (SkippedFiles) {
            wprintf(L", %I64u that can't be moved", SkippedFiles);
        }
        if (BusyFiles) {
            wprintf(L", %I64u in use", BusyFiles);
        }
        if (FailedFiles) {
            wprintf(L", %I64u errors", FailedFiles);
        }
        wprintf(L"\n\n");
        if (!FlushFileBuffers(Volume) && !Error) {
            Error = GetLastError();
            PrintError(L"The volume can't be written", Error);
        }
        if (!Error && !Stopping) {
            Error = ScanVolume(Letter, L"After:", FALSE, NULL);
        }
    }
    if (Stopping) {
        wprintf(L"Stopped. The volume can be used normally.\n");
    }
    Result = (Error || FailedFiles) ? 1 : 0;

out:
    UnlockDisks(&Lock);
    CloseHandle(Volume);
    return Result;
}

static int RunCommand(WCHAR *Command)
{
    STARTUPINFOW        Startup = {0};
    PROCESS_INFORMATION Process = {0};
    DWORD               Code = 1;

    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL,
                        &Startup, &Process)) {
        PrintError(Command, GetLastError());
        return 1;
    }
    WaitForSingleObject(Process.hProcess, INFINITE);
    GetExitCodeProcess(Process.hProcess, &Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return (int)Code;
}

/* The settings that the user has chosen in "Optimize Drives" of Windows are
   those of its task. Returns FALSE if the task is disabled. Period is how often
   it's done, as "P7D", and is not modified if this can't be found. */
static BOOL GetWindowsTask(WCHAR *Period, size_t Max)
{
    static WCHAR    Text[32768];
    WCHAR           File[MAX_PATH + 64], *Start, *End;
    HANDLE          Handle;
    DWORD           Bytes = 0;

    if (!GetSystemDirectoryW(File, MAX_PATH)) {
        return TRUE;
    }
    wcscat_s(File, ARRAYSIZE(File), WINDOWS_TASK);
    Handle = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                         FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE) {
        return TRUE;
    }
    if (!ReadFile(Handle, Text, sizeof(Text) - sizeof(WCHAR), &Bytes, NULL)) {
        Bytes = 0;
    }
    CloseHandle(Handle);
    Text[Bytes / sizeof(WCHAR)] = 0;

    Start = wcsstr(Text, L"<Period>");
    if (Start) {
        Start += wcslen(L"<Period>");
        End = wcschr(Start, L'<');
        if (End && End > Start && (size_t)(End - Start) < Max &&
            wcsspn(Start, L"PTDWMYHS0123456789") == (size_t)(End - Start)) {
            *End = 0;
            wcscpy_s(Period, Max, Start);
            *End = L'<';
        }
    }

    Start = wcsstr(Text, L"<Settings>");
    return !Start || !wcsstr(Start, L"<Enabled>false</Enabled>");
}

/* Windows optimizes its own volumes with a task that has the same settings: it
   is a part of the automatic maintenance, once a week, when the computer is not
   used and is not on battery. The task is stopped when somebody comes back. */
static int InstallTask(BOOL Install, const WCHAR *Period)
{
    static const WCHAR  Format[] =
        L"\xFEFF<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.4\" xmlns=\"http://schemas.microsoft.com/windows/"
        L"2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>Defragments the ext3 and ext4 volumes "
        L"of hard disks, and trims those of solid-state drives.</Description>"
        L"</RegistrationInfo>\r\n"
        L"<Triggers/>\r\n"
        L"<Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings>\r\n"
        L"<MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"<StartWhenAvailable>true</StartWhenAvailable>\r\n"
        L"<DisallowStartIfOnBatteries>true</DisallowStartIfOnBatteries>\r\n"
        L"<StopIfGoingOnBatteries>true</StopIfGoingOnBatteries>\r\n"
        L"<IdleSettings><StopOnIdleEnd>true</StopOnIdleEnd>"
        L"<RestartOnIdle>false</RestartOnIdle></IdleSettings>\r\n"
        L"<UseUnifiedSchedulingEngine>true</UseUnifiedSchedulingEngine>\r\n"
        L"<MaintenanceSettings><Period>%s</Period><Deadline>%s</Deadline>"
        L"</MaintenanceSettings>\r\n"
        L"</Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>\"%s\"</Command>"
        L"<Arguments>/AUTO</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n";
    static WCHAR    Text[ARRAYSIZE(Format) + MAX_PATH + 64];
    WCHAR           Program[MAX_PATH], System[MAX_PATH];
    WCHAR           File[MAX_PATH + 4];
    WCHAR           Command[1024];
    HANDLE          Handle;
    DWORD           Bytes, Size;
    BOOL            Written;
    int             Result;

    if (!GetSystemDirectoryW(System, ARRAYSIZE(System))) {
        return 1;
    }
    if (!Install) {
        swprintf_s(Command, ARRAYSIZE(Command),
                   L"\"%s\\schtasks.exe\" /Delete /TN \"%s\" /F", System,
                   TASK_NAME);
        return RunCommand(Command);
    }

    Size = GetModuleFileNameW(NULL, Program, ARRAYSIZE(Program));
    if (!Size || Size >= ARRAYSIZE(Program) || wcschr(Program, L'&')) {
        fwprintf(stderr, L"The task can't be created.\n");
        return 1;
    }
    /* not in a folder where everybody can write, since the task will run as
       the system */
    swprintf_s(File, ARRAYSIZE(File), L"%s.xml", Program);
    /* the deadline must be longer than the period */
    swprintf_s(Text, ARRAYSIZE(Text), Format, Period,
               !wcscmp(Period, L"P7D") || !wcscmp(Period, L"P1D") ? L"P1M" :
               L"P2M", Program);

    Handle = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (Handle == INVALID_HANDLE_VALUE) {
        PrintError(File, GetLastError());
        return 1;
    }
    Size = (DWORD)(wcslen(Text) * sizeof(WCHAR));
    Written = WriteFile(Handle, Text, Size, &Bytes, NULL) && Bytes == Size;
    CloseHandle(Handle);
    Result = 1;
    if (Written) {
        swprintf_s(Command, ARRAYSIZE(Command),
                   L"\"%s\\schtasks.exe\" /Create /TN \"%s\" /XML \"%s\" /F",
                   System, TASK_NAME, File);
        Result = RunCommand(Command);
    }
    DeleteFileW(File);
    return Result;
}

/* defrag.com of VolFormat, if it's installed, starts this program when the user
   types "defrag X:". Without it these values do nothing. The library that checks
   the volumes for chkdsk can be registered in the same key. See
   https://github.com/Alfly-Alyx/VolFormat/blob/main/docs/adding-a-filesystem.md */
static const WCHAR *const Checker[][2] = {
    { L"OptimizeArguments", L"%1" },
    { L"OptimizeAnalyze",   L"%1 /A" },
    { L"OptimizeDefrag",    L"%1 /D" },
    { L"OptimizeTrim",      L"%1 /L" },
    { L"OptimizeProgram",   NULL }
};

static LONG SetString(HKEY Key, const WCHAR *Name, const WCHAR *Text)
{
    return RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Text,
                          (DWORD)((wcslen(Text) + 1) * sizeof(WCHAR)));
}

static void RegisterProgram(BOOL Install)
{
    /* the magic number and the revision, which is 0 or 1 */
    static const WCHAR  Signatures[] =
        L"1080:53EF+1100:00000000 1080:53EF+1100:01000000";
    static const WCHAR *const Parents[] = { CHECKERS_KEY L"\\" CHECKER_NAME,
                                            CHECKERS_KEY, VOLFORMAT_KEY };
    WCHAR   Program[MAX_PATH];
    HKEY    Key;
    DWORD   Size, Keys, Values, i;
    LONG    Error;

    if (Install) {
        Size = GetModuleFileNameW(NULL, Program, ARRAYSIZE(Program));
        if (!Size || Size >= ARRAYSIZE(Program)) {
            return;
        }
        Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Parents[0], 0, NULL, 0,
                                KEY_READ | KEY_WRITE, NULL, &Key, NULL);
        if (!Error) {
            if (RegQueryValueExW(Key, L"Signatures", NULL, NULL, NULL, NULL)) {
                Error = SetString(Key, L"Signatures", Signatures);
            }
            for (i = 0; i < ARRAYSIZE(Checker) && !Error; i++) {
                Error = SetString(Key, Checker[i][0],
                                  Checker[i][1] ? Checker[i][1] : Program);
            }
            RegCloseKey(Key);
        }
        if (Error) {
            PrintError(Parents[0], Error);
        }
        return;
    }

    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, Parents[0], 0, KEY_READ | KEY_WRITE,
                       &Key)) {
        for (i = 0; i < ARRAYSIZE(Checker); i++) {
            RegDeleteValueW(Key, Checker[i][0]);
        }
        /* is it still used for chkdsk ? */
        if (RegQueryValueExW(Key, L"Library", NULL, NULL, NULL, NULL) ==
            ERROR_FILE_NOT_FOUND) {
            RegDeleteValueW(Key, L"Signatures");
        }
        RegCloseKey(Key);
    }

    /* other programs can have their own keys and values there */
    for (i = 0; i < ARRAYSIZE(Parents); i++) {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Parents[i], 0, KEY_READ, &Key)) {
            continue;
        }
        Error = RegQueryInfoKeyW(Key, NULL, NULL, NULL, &Keys, NULL, NULL,
                                 &Values, NULL, NULL, NULL, NULL);
        RegCloseKey(Key);
        if (Error || Keys || Values) {
            break;
        }
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, Parents[i]);
    }
}

static int Usage(void)
{
    wprintf(L"Optimizes an ext2, ext3 or ext4 volume: the files of a hard disk "
            L"are\ndefragmented, the free space of a solid-state drive is "
            L"trimmed.\n\n"
            L"Ext2Defrag X: [/A | /D | /L] [/V]\n"
            L"Ext2Defrag X: /EXCLUDE | /INCLUDE\n"
            L"Ext2Defrag /AUTO | /INSTALL | /UNINSTALL\n\n"
            L"  /A          only analyze the volume, nothing is changed\n"
            L"  /D          defragment, even a solid-state drive\n"
            L"  /L          trim, even if it does not look like a solid-state "
            L"drive\n"
            L"  /V          show the name of each fragmented file\n"
            L"  /EXCLUDE    never optimize this volume automatically\n"
            L"  /INCLUDE    optimize it automatically again\n"
            L"  /AUTO       optimize all the ext3 and ext4 volumes that need "
            L"it\n"
            L"  /INSTALL    do this every week, in the automatic maintenance of "
            L"Windows\n"
            L"  /UNINSTALL  don't do it any more\n\n"
            L"The files can be used in the meantime. Press Ctrl+C to stop.\n");
    return 2;
}

int wmain(int argc, wchar_t **argv)
{
    WCHAR   Letter = 0, Root[] = L"?:\\";
    DWORD   Drives;
    ACTION  Action = ActionBest;
    BOOL    Auto = FALSE;
    UINT    Type;
    WCHAR   Period[32] = L"P7D", Before[32];
    DWORD   Error, Size = sizeof(Before);
    int     i, Options = 0, Exclude = -1, Result = 0;

    if (argc == 2 && !_wcsicmp(argv[1], L"/install")) {
        RegisterProgram(TRUE);
        GetWindowsTask(Period, ARRAYSIZE(Period));
        Result = InstallTask(TRUE, Period);
        if (!Result) {
            RegSetKeyValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, L"Period", REG_SZ,
                            Period, (DWORD)(wcslen(Period) + 1) * sizeof(WCHAR));
        }
        return Result;
    }
    if (argc == 2 && !_wcsicmp(argv[1], L"/uninstall")) {
        RegisterProgram(FALSE);
        RegDeleteTreeW(HKEY_LOCAL_MACHINE, SETTINGS_KEY);
        return InstallTask(FALSE, NULL);
    }

    for (i = 1; i < argc; i++) {
        if (iswalpha(argv[i][0]) && argv[i][1] == L':' && !Letter &&
            (!argv[i][2] || (argv[i][2] == L'\\' && !argv[i][3]))) {
            Letter = towupper(argv[i][0]);
        } else if (argv[i][0] != L'/' && argv[i][0] != L'-') {
            return Usage();
        } else if (!_wcsicmp(argv[i] + 1, L"a")) {
            Action = ActionAnalyze;
            Options++;
        } else if (!_wcsicmp(argv[i] + 1, L"d")) {
            Action = ActionDefrag;
            Options++;
        } else if (!_wcsicmp(argv[i] + 1, L"l")) {
            Action = ActionTrim;
            Options++;
        } else if (!_wcsicmp(argv[i] + 1, L"exclude")) {
            Exclude = 1;
            Options++;
        } else if (!_wcsicmp(argv[i] + 1, L"include")) {
            Exclude = 0;
            Options++;
        } else if (!_wcsicmp(argv[i] + 1, L"auto")) {
            Auto = TRUE;
        } else if (!_wcsicmp(argv[i] + 1, L"v")) {
            Verbose = TRUE;
        } else {
            return Usage();
        }
    }
    if (Options > 1 || (Auto ? (Letter || Options) : !Letter)) {
        return Usage();
    }

    setvbuf(stdout, NULL, _IONBF, 0);
    SetConsoleCtrlHandler(OnControl, TRUE);
    EnablePrivilege();

    if (Exclude >= 0) {
        Error = SetSetting(Letter, SETTING_EXCLUDE, Exclude);
        if (Error) {
            PrintError(L"The setting can't be saved", Error);
        }
        return Error ? 1 : 0;
    }
    if (!Auto) {
        return OptimizeVolume(Letter, Action, FALSE);
    }

    /* follow what the user has chosen for the other volumes */
    if (!GetWindowsTask(Period, ARRAYSIZE(Period))) {
        wprintf(L"The optimization of drives is disabled in Windows.\n");
        return 0;
    }
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, L"Period", RRF_RT_REG_SZ,
                      NULL, Before, &Size) &&
        wcscmp(Before, Period) && !InstallTask(TRUE, Period)) {
        RegSetKeyValueW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, L"Period", REG_SZ,
                        Period, (DWORD)(wcslen(Period) + 1) * sizeof(WCHAR));
    }

    SetErrorMode(SEM_FAILCRITICALERRORS);
    Drives = GetLogicalDrives();
    for (i = 0; i < 26 && !Stopping; i++) {
        Root[0] = (WCHAR)(L'A' + i);
        Type = GetDriveTypeW(Root);
        if ((Drives & (1UL << i)) &&
            (Type == DRIVE_FIXED || Type == DRIVE_REMOVABLE)) {
            Result |= OptimizeVolume(Root[0], ActionBest, TRUE);
        }
    }
    return Result;
}
