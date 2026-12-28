/*
 * bitlocker.h: finds what BitLocker keeps for itself inside of a volume.
 */

#ifndef _BITLOCKER_H_
#define _BITLOCKER_H_

#include <windows.h>
#include "mkext.h"

#define BITLOCKER_MAX_RANGES    4
#define BITLOCKER_BUFFER_SIZE   65536

DWORD GetBitLockerRanges(HANDLE Volume, ULONGLONG VolumeSize, DWORD SectorSize,
                         PUCHAR Buffer, MKEXT_RANGE *Ranges, uint32_t *Count);

#endif /* _BITLOCKER_H_ */
