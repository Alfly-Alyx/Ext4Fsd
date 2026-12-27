/*
 * probe.c: shows what chkdsk.exe passes to ChkdskEx. Built as uraw.dll, it
 * only prints its arguments and reads nothing from the volume.
 * With PROBE_CHAIN it then calls ChkdskEx of the DLL in the environment
 * variable PROBE_CHAIN with the same arguments, like a common uraw.dll would.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef struct { PVOID Table, Reserved; PWSTR String; } DSTRING;
typedef struct { UCHAR Major, Minor; ULONG Flags; } CHKDSK_OPTIONS;
typedef BOOL (WINAPI *CHKDSKEX)(DSTRING *, PVOID, BOOLEAN, CHKDSK_OPTIONS *, PULONG);

static HMODULE Module;

static void Print(const char *Text)
{
    DWORD Bytes;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Text, (DWORD)strlen(Text), &Bytes, NULL);
}

BOOL WINAPI ChkdskEx(DSTRING *Volume, PVOID Message, BOOLEAN Fix,
                     CHKDSK_OPTIONS *Options, PULONG ExitStatus)
{
    WCHAR Path[MAX_PATH], Exe[MAX_PATH], Chain[MAX_PATH];
    char Text[1200], Value[16];

    GetModuleFileNameW(Module, Path, MAX_PATH);
    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    _snprintf(Text, sizeof(Text), "PROBE dll=%ls exe=%ls volume=%ls fix=%u version=%u.%u flags=0x%08lX status_before=%ld message=%s\r\n",
              Path, Exe, Volume->String, Fix, Options->Major, Options->Minor,
              Options->Flags, ExitStatus ? (long)*ExitStatus : -1, Message ? "yes" : "no");
    Print(Text);

    if (GetEnvironmentVariableW(L"PROBE_CHAIN", Chain, MAX_PATH)) {
        HMODULE Dll = LoadLibraryExW(Chain, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        CHKDSKEX Next = Dll ? (CHKDSKEX)GetProcAddress(Dll, "ChkdskEx") : NULL;
        if (Next) return Next(Volume, Message, Fix, Options, ExitStatus);
        Print("PROBE chain not loaded\r\n");
    }
    *ExitStatus = GetEnvironmentVariableA("PROBE_STATUS", Value, 16) ? Value[0] - '0' : 0;
    SetLastError(0);
    return GetEnvironmentVariableA("PROBE_RESULT", Value, 16) ? Value[0] == '1' : TRUE;
}

BOOL WINAPI FormatEx(PVOID a, PVOID b, PVOID c, ULONG d)
{
    (void)a; (void)b; (void)c; (void)d;
    Print("PROBE FormatEx called\r\n");
    return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    (void)Reserved;
    if (Reason == DLL_PROCESS_ATTACH) Module = Instance;
    return TRUE;
}
