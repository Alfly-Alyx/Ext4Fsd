/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             misc.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Ext2Sleep)
#endif

ULONG
Ext2Log2(ULONG Value)
{
    ULONG Order = 0;

    ASSERT(Value > 0);

    while (Value) {
        Order++;
        Value >>= 1;
    }

    return (Order - 1);
}

/* The built in functions RtlTimeToSecondsSince1970 and RtlSecondsSince1970ToTime is
 * not "year 2038 safe" because they use 32-bit seconds. The new functions
 * Ext2TimeToSecondsSince1970 and Ext2SecondsSince1970ToTime is a reimplementation
 * that uses 64-bit seconds.
 * 
 * The superblock has new time fields ending in "_hi" containing the high 8-bit of
 * the seconds and the existing time fields contain the lower 32-bit.
 * 
 * The inodes has new time fields ending in "_extra". They contain both the high
 * 2-bit of the seconds, that is bit 33 and 34 and also the nano seconds encoded
 * as (nsec << 2 | epoch) The existing fields contain the low 32-bit of the seconds.
 * 
 * Windows system time is in number of 100 nano seconds.
*/

VOID
Ext2TimeToSecondsSince1970(
    IN PLARGE_INTEGER SysTime,
    OUT PULONG SecondsSince1970LowPart,
    OUT PULONG SecondsSince1970HighPart)
{
    LARGE_INTEGER LinuxTime;

    LinuxTime.QuadPart = SysTime->QuadPart / (ULONGLONG)TICKSPERSEC - SECS_1601_TO_1970;

    *SecondsSince1970LowPart = LinuxTime.LowPart;
    *SecondsSince1970HighPart = LinuxTime.HighPart;
}

VOID
Ext2SecondsSince1970ToTime(
    IN ULONG SecondsSince1970LowPart,
    IN ULONG SecondsSince1970HighPart,
    OUT PLARGE_INTEGER SysTime)
{
    SysTime->QuadPart = (((LONGLONG)SecondsSince1970HighPart << 32) + SecondsSince1970LowPart) * (ULONGLONG)TICKSPERSEC + TICKS_1601_TO_1970;
}

VOID
Ext2SetInodeTime(
    IN PLARGE_INTEGER SysTime,
    OUT PULONG i_time,
    OUT PULONG i_time_extra)
{
    LARGE_INTEGER LinuxTime;
    ULONG epoch, nano_sec;

    Ext2TimeToSecondsSince1970(SysTime, &LinuxTime.LowPart, &LinuxTime.HighPart);
    epoch = ((LinuxTime.QuadPart - (signed int)LinuxTime.QuadPart) >> 32) & EXT4_EPOCH_MASK;
    nano_sec = (SysTime->QuadPart % (ULONGLONG)TICKSPERSEC) * 100;
    /* i_time is lower 32-bit and i_time_extra is (nsec << 2 | epoch) */
    *i_time = LinuxTime.LowPart;
    *i_time_extra = (epoch | (nano_sec << EXT4_EPOCH_BITS));
}

LARGE_INTEGER
Ext2GetInodeTime(
    IN ULONG i_time,
    IN ULONG i_time_extra)
{
    LARGE_INTEGER LinuxTime, SysTime;
    ULONG epoch, nano_sec;

    /* i_time is lower 32-bit and i_time_extra is (nsec << 2 | epoch) */
    epoch = i_time_extra & EXT4_EPOCH_MASK;
    nano_sec = (i_time_extra & EXT4_NSEC_MASK) >> EXT4_EPOCH_BITS;
    LinuxTime.QuadPart = (signed)i_time + ((ULONGLONG)epoch << 32);
    Ext2SecondsSince1970ToTime(LinuxTime.LowPart, LinuxTime.HighPart, &SysTime);
    SysTime.QuadPart += nano_sec / 100;

    return SysTime;
}

static BOOLEAN
Ext2IsUtf8(struct nls_table * PageTable)
{
    return strcmp(PageTable->charset, "utf8") == 0;
}

/* convert one character, uc gets 2 values (a surrogate pair) above 0xFFFF */
static int
Ext2MbToUnicode(
    struct nls_table *     PageTable,
    IN     PUCHAR          Mb,
    IN     int             Length,
    OUT    WCHAR           uc[2],
    OUT    int *           Count )
{
    int  mbc;
    long l;

    *Count = 1;
    mbc = PageTable->char2uni(Mb, Length, &uc[0]);
    if (mbc > 0 || !Ext2IsUtf8(PageTable)) {
        return mbc;
    }

    mbc = utf8_mbtouc(&l, Mb, Length);
    if (mbc <= 0 || l < 0x10000 || l > 0x10FFFF) {
        return -EINVAL;
    }

    l -= 0x10000;
    uc[0] = (WCHAR)(0xD800 + (l >> 10));
    uc[1] = (WCHAR)(0xDC00 + (l & 0x3FF));
    *Count = 2;

    return mbc;
}

/* convert one character or one surrogate pair, Count is what was used */
static int
Ext2UnicodeToMb(
    struct nls_table *     PageTable,
    IN     PWCHAR          uc,
    IN     int             Length,
    OUT    PUCHAR          Mb,
    IN     int             MbLength,
    OUT    int *           Count )
{
    if (Length >= 2 && (uc[0] & 0xFC00) == 0xD800 &&
            (uc[1] & 0xFC00) == 0xDC00 && Ext2IsUtf8(PageTable)) {
        *Count = 2;
        return utf8_uctomb(Mb, 0x10000 + ((long)(uc[0] - 0xD800) << 10) +
                           (uc[1] - 0xDC00), MbLength);
    }

    *Count = 1;
    return PageTable->uni2char(uc[0], Mb, MbLength);
}

ULONG
Ext2MbsToUnicode(
    struct nls_table *     PageTable,
    IN OUT PUNICODE_STRING Unicode,
    IN     PANSI_STRING    Mbs   )
{
    ULONG Length = 0;
    int i, mbc = 0, count;
    WCHAR  uc[2];

    /* Count the length of the resulting Unicode. */
    for (i = 0; i < Mbs->Length; i += mbc) {

        mbc = Ext2MbToUnicode(
                  PageTable,
                  (PUCHAR)&(Mbs->Buffer[i]),
                  Mbs->Length - i,
                  uc,
                  &count
              );

        if (mbc <= 0) {

            /* invalid character. */
            if (mbc == 0 && Length > 0) {
                break;
            }
            return 0;
        }

        Length += count * sizeof(WCHAR);
    }

    if (Unicode) {
        if (Unicode->MaximumLength < Length) {

            DbgBreak();
            return 0;
        }

        Unicode->Length = 0;
        mbc = 0;

        for (i = 0; i < Mbs->Length; i += mbc) {

            mbc = Ext2MbToUnicode(
                      PageTable,
                      (PUCHAR)&(Mbs->Buffer[i]),
                      Mbs->Length - i,
                      uc,
                      &count
                  );
            RtlCopyMemory(
                &Unicode->Buffer[Unicode->Length/2],
                uc,
                count * sizeof(WCHAR)
            );
            Unicode->Length += (USHORT)(count * sizeof(WCHAR));
        }
    }

    return Length;
}

ULONG
Ext2UnicodeToMbs (
    struct nls_table *  PageTable,
    IN OUT PANSI_STRING Mbs,
    IN PUNICODE_STRING  Unicode)
{
    ULONG Length = 0;
    UCHAR mbs[0x10];
    int i, mbc, count;

    /* Count the length of the resulting mbc-8. */
    for (i = 0; i < (Unicode->Length / 2); i += count) {

        RtlZeroMemory(mbs, 0x10);
        mbc = Ext2UnicodeToMb(
                  PageTable,
                  &Unicode->Buffer[i],
                  Unicode->Length / 2 - i,
                  mbs,
                  0x10,
                  &count
              );

        if (mbc <= 0) {

            /* Invalid character. */
            return 0;
        }

        Length += mbc;
    }

    if (Mbs) {

        if (Mbs->MaximumLength < Length) {

            DbgBreak();
            return 0;
        }

        Mbs->Length = 0;

        for (i = 0; i < (Unicode->Length / 2); i += count) {

            mbc = Ext2UnicodeToMb(
                      PageTable,
                      &Unicode->Buffer[i],
                      Unicode->Length / 2 - i,
                      mbs,
                      0x10,
                      &count
                  );

            RtlCopyMemory(
                (PUCHAR)&(Mbs->Buffer[Mbs->Length]),
                &mbs[0],
                mbc
            );

            Mbs->Length += (USHORT)mbc;
        }
    }

    return Length;
}

/*
 * Older versions of the driver wrote a character above 0xFFFF as two surrogates
 * of 3 bytes each, which is not valid UTF-8. Convert the name of an entry to
 * that form, so that the files created that way can still be opened. Returns
 * FALSE if there is no such character in the name.
 */
BOOLEAN
Ext2SplitSurrogates(
    IN PEXT2_VCB         Vcb,
    IN OUT struct dentry *de
)
{
    PUCHAR  Old = (PUCHAR)de->d_name.name, New;
    ULONG   Length = de->d_name.len, Extra = 0, i, n = 0;
    long    l;

    if (!Vcb->Codepage.PageTable || !Ext2IsUtf8(Vcb->Codepage.PageTable)) {
        return FALSE;
    }

    for (i = 0; i < Length; i++) {
        if (Old[i] >= 0xF0) {
            Extra += 2;
        }
    }
    if (Extra == 0 || Length + Extra > EXT2_NAME_LEN) {
        return FALSE;
    }

    New = Ext2AllocatePool(PagedPool, Length + Extra + 1, 'EB2E');
    if (!New) {
        return FALSE;
    }

    for (i = 0; i < Length; ) {
        if (Old[i] >= 0xF0 && utf8_mbtouc(&l, &Old[i], Length - i) == 4) {
            l -= 0x10000;
            n += utf8_uctomb(&New[n], 0xD800 + (l >> 10), 3);
            n += utf8_uctomb(&New[n], 0xDC00 + (l & 0x3FF), 3);
            i += 4;
        } else {
            New[n++] = Old[i++];
        }
    }
    New[n] = 0;

    Ext2FreePool(Old, 'EB2E');
    de->d_name.name = New;
    de->d_name.len = n;

    return TRUE;
}

ULONG
Ext2OEMToUnicodeSize(
    IN PEXT2_VCB        Vcb,
    IN PANSI_STRING     Oem
)
{
    ULONG   Length = 0;

    if (Vcb->Codepage.PageTable) {
        Length = Ext2MbsToUnicode(Vcb->Codepage.PageTable, NULL, Oem);
        if (Length > 0) {
            goto errorout;
        }
    }

    Length = RtlOemStringToCountedUnicodeSize(Oem);

errorout:

    return Length;
}

NTSTATUS
Ext2OEMToUnicode(
    IN PEXT2_VCB           Vcb,
    IN OUT PUNICODE_STRING Unicode,
    IN     POEM_STRING     Oem
)
{
    NTSTATUS  Status;

    if (Vcb->Codepage.PageTable) {
        Status = Ext2MbsToUnicode(Vcb->Codepage.PageTable,
                                  Unicode, Oem);

        if (Status >0 && Status == Unicode->Length) {
            Status = STATUS_SUCCESS;
            goto errorout;
        }
    }

    Status = RtlOemStringToUnicodeString(
                 Unicode, Oem, FALSE );

    if (!NT_SUCCESS(Status)) {
        DbgBreak();
        goto errorout;
    }

errorout:

    return Status;
}

ULONG
Ext2UnicodeToOEMSize(
    IN PEXT2_VCB       Vcb,
    IN PUNICODE_STRING Unicode
)
{
    ULONG   Length = 0;

    if (Vcb->Codepage.PageTable) {
        Length = Ext2UnicodeToMbs(Vcb->Codepage.PageTable,
                                  NULL, Unicode);
        if (Length > 0) {
            return Length;
        }

        DbgBreak();
    }

    return RtlxUnicodeStringToOemSize(Unicode);
}

NTSTATUS
Ext2UnicodeToOEM (
    IN PEXT2_VCB        Vcb,
    IN OUT POEM_STRING  Oem,
    IN PUNICODE_STRING  Unicode)
{
    NTSTATUS Status;

    if (Vcb->Codepage.PageTable) {

        Status = Ext2UnicodeToMbs(Vcb->Codepage.PageTable,
                                  Oem, Unicode);
        if (Status > 0 && Status == Oem->Length) {
            Status = STATUS_SUCCESS;
        } else {
            Status = STATUS_UNSUCCESSFUL;
            DbgBreak();
        }

        goto errorout;
    }

    Status = RtlUnicodeStringToOemString(
                 Oem, Unicode, FALSE );

    if (!NT_SUCCESS(Status))
    {
        DbgBreak();
        goto errorout;
    }

errorout:

    return Status;
}

VOID
Ext2Sleep(ULONG ms)
{
    LARGE_INTEGER Timeout;
    Timeout.QuadPart = (LONGLONG)ms*1000*(-10); /* ms/1000 sec*/
    KeDelayExecutionThread(KernelMode, TRUE, &Timeout);
}

/* An operation that modifies several blocks can't stop in the middle because memory
   is missing: only its first half would be written. So it waits, but not for ever,
   since it can hold locks that are needed to free memory. An operation that was not
   started yet is refused, see Ext2IsMemoryAvailable. */

#define EXT2_MEMORY_WAIT    ((ULONGLONG)10 * 10 * 1000 * 1000)  /* 10 seconds */

/* When was memory missing for the last time? */
static LONGLONG Ext2MemoryMissed = 0;

/* Something could not be allocated. Returns TRUE after a short time if it must be
   tried again. Start is 0 the first time. */
BOOLEAN
Ext2WaitForMemory(IN OUT PULONGLONG Start)
{
    ULONGLONG   Now = KeQueryInterruptTime();

    InterlockedExchange64(&Ext2MemoryMissed, (LONGLONG)Now);

    if (KeGetCurrentIrql() > APC_LEVEL) {
        return FALSE;
    }

    if (*Start == 0) {
        *Start = Now;
    } else if (Now - *Start >= EXT2_MEMORY_WAIT) {
        return FALSE;
    }

    Ext2Sleep(50);

    return TRUE;
}

/* Can an operation be started? Nothing is checked if memory was not missing during
   the last seconds. */
BOOLEAN
Ext2IsMemoryAvailable(VOID)
{
    LONGLONG    Missed = InterlockedCompareExchange64(&Ext2MemoryMissed, 0, 0);
    PVOID       Buffer;

    if (Missed == 0 ||
        KeQueryInterruptTime() - (ULONGLONG)Missed > EXT2_MEMORY_WAIT) {
        return TRUE;
    }

    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, 'PM2E');
    if (Buffer == NULL) {
        return FALSE;
    }
    Ext2FreePool(Buffer, 'PM2E');

    return TRUE;
}

/* For structures that are allocated in the middle of an operation */
PVOID
Ext2AllocateFromList(IN PNPAGED_LOOKASIDE_LIST List)
{
    PVOID       Entry;
    ULONGLONG   Start = 0;

    do {
        Entry = ExAllocateFromNPagedLookasideList(List);
    } while (Entry == NULL && Ext2WaitForMemory(&Start));

    return Entry;
}

int Ext2LinuxError (NTSTATUS Status)
{
    switch (Status) {
    case STATUS_ACCESS_DENIED:
        return (-EACCES);

    case STATUS_ACCESS_VIOLATION:
        return (-EFAULT);

    case STATUS_BUFFER_TOO_SMALL:
        return (-ETOOSMALL);

    case STATUS_INVALID_PARAMETER:
        return (-EINVAL);

    case STATUS_NOT_IMPLEMENTED:
    case STATUS_NOT_SUPPORTED:
        return (-EOPNOTSUPP);

    case STATUS_INVALID_ADDRESS:
    case STATUS_INVALID_ADDRESS_COMPONENT:
        return (-EADDRNOTAVAIL);

    case STATUS_NO_SUCH_DEVICE:
    case STATUS_NO_SUCH_FILE:
    case STATUS_OBJECT_NAME_NOT_FOUND:
    case STATUS_OBJECT_PATH_NOT_FOUND:
    case STATUS_NETWORK_BUSY:
    case STATUS_INVALID_NETWORK_RESPONSE:
    case STATUS_UNEXPECTED_NETWORK_ERROR:
        return (-ENETDOWN);

    case STATUS_BAD_NETWORK_PATH:
    case STATUS_NETWORK_UNREACHABLE:
    case STATUS_PROTOCOL_UNREACHABLE:
        return (-ENETUNREACH);

    case STATUS_LOCAL_DISCONNECT:
    case STATUS_TRANSACTION_ABORTED:
    case STATUS_CONNECTION_ABORTED:
        return (-ECONNABORTED);

    case STATUS_REMOTE_DISCONNECT:
    case STATUS_LINK_FAILED:
    case STATUS_CONNECTION_DISCONNECTED:
    case STATUS_CONNECTION_RESET:
    case STATUS_PORT_UNREACHABLE:
        return (-ECONNRESET);

    case STATUS_INSUFFICIENT_RESOURCES:
        return (-ENOMEM);

    case STATUS_DISK_FULL:
        return (-ENOSPC);

    case STATUS_PAGEFILE_QUOTA:
    case STATUS_NO_MEMORY:
    case STATUS_CONFLICTING_ADDRESSES:
    case STATUS_QUOTA_EXCEEDED:
    case STATUS_TOO_MANY_PAGING_FILES:
    case STATUS_WORKING_SET_QUOTA:
    case STATUS_COMMITMENT_LIMIT:
    case STATUS_TOO_MANY_ADDRESSES:
    case STATUS_REMOTE_RESOURCES:
        return (-ENOBUFS);

    case STATUS_INVALID_CONNECTION:
        return (-ENOTCONN);

    case STATUS_PIPE_DISCONNECTED:
        return (-ESHUTDOWN);

    case STATUS_TIMEOUT:
    case STATUS_IO_TIMEOUT:
    case STATUS_LINK_TIMEOUT:
        return (-ETIMEDOUT);

    case STATUS_REMOTE_NOT_LISTENING:
    case STATUS_CONNECTION_REFUSED:
        return (-ECONNREFUSED);

    case STATUS_HOST_UNREACHABLE:
        return (-EHOSTUNREACH);

    case STATUS_CANT_WAIT:
    case STATUS_PENDING:
        return (-EAGAIN);

    case STATUS_DEVICE_NOT_READY:
        return (-EIO);

    case STATUS_CANCELLED:
    case STATUS_REQUEST_ABORTED:
        return (-EINTR);

    case STATUS_BUFFER_OVERFLOW:
    case STATUS_INVALID_BUFFER_SIZE:
        return (-EMSGSIZE);

    case STATUS_ADDRESS_ALREADY_EXISTS:
        return (-EADDRINUSE);
    }

    if (NT_SUCCESS (Status))
        return 0;

    return (-EINVAL);
}

NTSTATUS Ext2WinntError(int rc)
{
    switch (rc) {

    case 0:
        return STATUS_SUCCESS;

    case -EPERM:
    case -EACCES:
        return STATUS_ACCESS_DENIED;

    case -ENOENT:
        return  STATUS_OBJECT_NAME_NOT_FOUND;

    case -EFAULT:
        return STATUS_ACCESS_VIOLATION;

    case -ETOOSMALL:
        return STATUS_BUFFER_TOO_SMALL;

    case -EBADMSG:
    case -EBADF:
    case -EINVAL:
    case -EFBIG:
        return STATUS_INVALID_PARAMETER;

    case -EBUSY:
        return STATUS_DEVICE_BUSY;

/*    case -ENOSYS:
        return STATUS_NOT_IMPLEMENTED;*/

    case -ENOSPC:
        return STATUS_DISK_FULL;

    case -EOPNOTSUPP:
        return STATUS_NOT_SUPPORTED;

/*    case -EDEADLK:
        return STATUS_POSSIBLE_DEADLOCK;*/

    case -EEXIST:
        return STATUS_OBJECT_NAME_COLLISION;

    case -EIO:
        return STATUS_UNEXPECTED_IO_ERROR;

    case -ENOTDIR:
        return STATUS_NOT_A_DIRECTORY;

    case -EISDIR:
        return STATUS_FILE_IS_A_DIRECTORY;

/*    case -ENOTEMPTY:
        return STATUS_DIRECTORY_NOT_EMPTY;*/

    case -ENODEV:
        return STATUS_NO_SUCH_DEVICE;

    case -ENXIO:
        return STATUS_INVALID_ADDRESS;

    case -EADDRNOTAVAIL:
        return STATUS_INVALID_ADDRESS;

    case -ENETDOWN:
        return STATUS_UNEXPECTED_NETWORK_ERROR;

    case -ENETUNREACH:
        return STATUS_NETWORK_UNREACHABLE;

    case -ECONNABORTED:
        return STATUS_CONNECTION_ABORTED;

    case -ECONNRESET:
        return STATUS_CONNECTION_RESET;

    case -ENOMEM:
        return STATUS_INSUFFICIENT_RESOURCES;

    case -ENOBUFS:
        return STATUS_NO_MEMORY;

    case -ENOTCONN:
        return STATUS_INVALID_CONNECTION;

    case -ESHUTDOWN:
        return STATUS_CONNECTION_DISCONNECTED;

    case -ETIMEDOUT:
        return STATUS_TIMEOUT;

    case -ECONNREFUSED:
        return STATUS_CONNECTION_REFUSED;

    case -EHOSTUNREACH:
        return STATUS_HOST_UNREACHABLE;

    case -EAGAIN:
        return STATUS_CANT_WAIT;

    case -EINTR:
        return  STATUS_CANCELLED;

    case -EMSGSIZE:
        return STATUS_INVALID_BUFFER_SIZE;

    case -EADDRINUSE:
        return STATUS_ADDRESS_ALREADY_EXISTS;
    }

    return STATUS_UNSUCCESSFUL;
}

BOOLEAN Ext2IsDot(PUNICODE_STRING name)
{
    return (name->Length == 2 && name->Buffer[0] == L'.');
}

BOOLEAN Ext2IsDotDot(PUNICODE_STRING name)
{
    return (name->Length == 4 && name->Buffer[0] == L'.' &&
            name->Buffer[1] == L'.');
}
