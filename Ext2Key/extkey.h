/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             extkey.h
 * PURPOSE:          What extkey.cpp and encrypt.cpp have in common.
 */

#ifndef _EXT_KEY_
#define _EXT_KEY_

#include <windows.h>

/* extkey.cpp. The caller of AskPassphrase clears Secret */
BOOL AskPassphrase(HWND Window, const WCHAR *Title, const WCHAR *Message, WCHAR *User, DWORD Error,
                   char *Secret, int Max);
WCHAR VolumeLetter(ULONG Volume);
void DescribeLuks(ULONG Volume, WCHAR *Out, size_t Max);
void RefreshDrives(DWORD Letters, LONG Event);
BOOL IsExtDrive(WCHAR Drive);
const WCHAR *EncryptTitle(void);

/* encrypt.cpp: for rundll32.exe, Arguments is the N of \Device\HarddiskVolumeN */
extern "C" void CALLBACK EncryptVolumeW(HWND Window, HINSTANCE Instance, LPWSTR Arguments, int Show);

#endif /* _EXT_KEY_ */
