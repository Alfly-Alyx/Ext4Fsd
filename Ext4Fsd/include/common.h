#ifndef _EXT2_COMMON_INCLUDE_
#define _EXT2_COMMON_INCLUDE_

/* global ioctl */
#define IOCTL_APP_VOLUME_PROPERTY \
CTL_CODE(FILE_DEVICE_UNKNOWN, 2000, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_APP_QUERY_PERFSTAT \
CTL_CODE(FILE_DEVICE_UNKNOWN, 2001, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_APP_MOUNT_POINT \
CTL_CODE(FILE_DEVICE_UNKNOWN, 2002, METHOD_BUFFERED, FILE_ANY_ACCESS)

/*
 * Tell the device which blocks are free (TRIM), as fstrim does on Linux. Must be
 * sent to a volume, with SeManageVolumePrivilege enabled. The driver can stop
 * before the end: call it again from NextLcn until the end of the volume.
 *
 * STATUS_NOT_SUPPORTED:        the device has no TRIM, or it's disabled
 * STATUS_JOURNAL_NOT_ACTIVE:   the bitmaps can't be trusted without a journal
 * STATUS_DISK_CORRUPT_ERROR:   e2fsck is needed first
 */
#define FSCTL_EXT2_TRIM_FREE_SPACE \
CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 3000, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _EXT2_TRIM_INPUT {
    LONGLONG    StartingLcn;
    LONGLONG    ClusterCount;
    LONGLONG    MinimumClusters;    /* smaller free ranges are ignored */
} EXT2_TRIM_INPUT, *PEXT2_TRIM_INPUT;

typedef struct _EXT2_TRIM_OUTPUT {
    LONGLONG    NextLcn;
    LONGLONG    TrimmedClusters;
} EXT2_TRIM_OUTPUT, *PEXT2_TRIM_OUTPUT;

/* volumes encrypted by Linux (LUKS), with EXT2_LUKS in and out */
#define IOCTL_APP_LUKS \
CTL_CODE(FILE_DEVICE_UNKNOWN, 2003, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* key of encrypted directories (fscrypt), with EXT2_ENCRYPTION_KEY in and out.
   Sent to the root directory of the volume, or to an encrypted directory, which then
   must be of this key: STATUS_WRONG_PASSWORD if it isn't. "\\.\X:" needs to be opened
   for reading, or Windows doesn't send it to the file system */
#define FSCTL_EXT2_ENCRYPTION_KEY \
CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 2100, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_APP_RESIZE \
CTL_CODE(FILE_DEVICE_UNKNOWN, 2004, METHOD_BUFFERED, FILE_ANY_ACCESS)


/* performance / memory allocaiton statistics */
#define PS_IRP_CONTEXT  0x00
#define PS_VCB          0x01
#define PS_FCB          0x02
#define PS_CCB          0x03
#define PS_MCB          0x04
#define PS_EXTENT       0x05
#define PS_RW_CONTEXT   0x06
#define PS_VPB          0x07
#define PS_FILE_NAME    0x08
#define PS_MCB_NAME     0x09
#define PS_INODE_NAME   0x0A
#define PS_DIR_ENTRY    0x0B
#define PS_DIR_PATTERN  0x0C
#define PS_DISK_EVENT   0x0D
#define PS_DISK_BUFFER  0x0E
#define PS_BLOCK_DATA   0x0F

#define PS_EXT2_INODE   0x10
#define PS_DENTRY       0x11
#define PS_BUFF_HEAD    0x12

#define PS_MAX_TYPE_V1  (0x10)
#define PS_MAX_TYPE_V2  (0x30)

typedef union {

    ULONG           Slot[PS_MAX_TYPE_V1];

    struct {
        ULONG       IrpContext;
        ULONG       Vcb;
        ULONG       Fcb;
        ULONG       Ccb;
        ULONG       Mcb;
        ULONG       Extent;
        ULONG       RwContext;   /* rw context */
        ULONG       Vpb;
        ULONG       FileName;
        ULONG       McbName;
        ULONG       InodeName;
        ULONG       DirEntry;    /* pDir */
        ULONG       DirPattern;  /* Ccb-> in Ext2QeuryDir */
        ULONG       ReadDiskEvent;
        ULONG       ReadDiskBuffer;
        ULONG       BlockData;   /* Ext2Expand&TruncateFile*/
    };

} EXT2_STAT_ARRAY_V1;

typedef union {

    ULONG           Slot[PS_MAX_TYPE_V2];

    struct {
        ULONG       IrpContext;
        ULONG       Vcb;
        ULONG       Fcb;
        ULONG       Ccb;
        ULONG       Mcb;
        ULONG       Extent;
        ULONG       RwContext;  /* rw context */
        ULONG       Vpb;
        ULONG       FileName;
        ULONG       McbName;
        ULONG       InodeName;
        ULONG       DirEntry;   /* pDir */
        ULONG       DirPattern; /* Ccb-> in Ext2QeuryDir */
        ULONG       ReadDiskEvent;
        ULONG       ReadDiskBuffer;
        ULONG       BlockData;  /* Ext2Expand&TruncateFile*/
        ULONG       Inodes;     /* inodes */
        ULONG       NameEntries;    /* name dentry */
        ULONG       BufferHead; /* Buffer Header allocations */
    };

} EXT2_STAT_ARRAY_V2;

typedef struct _EXT2_PERF_STATISTICS_V1 {

    /* totoal number of processed/being processed requests */
    struct {
        ULONG           Processed;
        ULONG           Current;
    } Irps [IRP_MJ_MAXIMUM_FUNCTION + 1];

    /* structure size */
    EXT2_STAT_ARRAY_V1  Unit;

    /* current memory allocation statistics */
    EXT2_STAT_ARRAY_V1  Current;

    /* memory allocated in bytes */
    EXT2_STAT_ARRAY_V1  Size;

    /* totoal memory allocation statistics */
    EXT2_STAT_ARRAY_V1  Total;

} EXT2_PERF_STATISTICS_V1, *PEXT2_PERF_STATISTICS_V1;

#define EXT2_PERF_STAT_MAGIC '2SPE'
#define EXT2_PERF_STAT_VER2   2

typedef struct _EXT2_PERF_STATISTICS_V2 {

    ULONG               Magic;      /* EPS2 */
    USHORT              Version;    /* 02 */
    USHORT              Length;     /* sizeof(EXT2_PERF_STATISTICS_V2) */

    /* totoal number of processed/being processed requests */
    struct {
        ULONG           Processed;
        ULONG           Current;
    } Irps [IRP_MJ_MAXIMUM_FUNCTION + 1];

    /* structure size */
    EXT2_STAT_ARRAY_V2  Unit;

    /* current memory allocation statistics */
    EXT2_STAT_ARRAY_V2  Current;

    /* memory allocated in bytes */
    EXT2_STAT_ARRAY_V2  Size;

    /* totoal memory allocation statistics */
    EXT2_STAT_ARRAY_V2  Total;

} EXT2_PERF_STATISTICS_V2, *PEXT2_PERF_STATISTICS_V2;

/* volume property ... */

#define EXT2_VOLUME_PROPERTY_MAGIC 'EVPM'

#define EXT2_FLAG_VP_SET_GLOBAL   0x00000001

#define APP_CMD_QUERY_VERSION     0x00000000 /* with global flag set */
#define APP_CMD_QUERY_CODEPAGES   0x00000001
#define APP_CMD_QUERY_PROPERTY    0x00000002
#define APP_CMD_SET_PROPERTY      0x00000003
#define APP_CMD_QUERY_PROPERTY2   0x00000004
#define APP_CMD_SET_PROPERTY2     0x00000005
#define APP_CMD_QUERY_PROPERTY3   0x00000006
#define APP_CMD_SET_PROPERTY3     0x00000007

#define CODEPAGE_MAXLEN     0x20
#define HIDINGPAT_LEN       0x20

typedef struct _EXT2_VOLUME_PROPERTY {
    ULONG               Magic;
    ULONG               Flags;
    ULONG               Command;
    BOOLEAN             bReadonly;
    BOOLEAN             bExt3Writable;
    BOOLEAN             bExt2;
    BOOLEAN             bExt3;
    CHAR                Codepage[CODEPAGE_MAXLEN];
} EXT2_VOLUME_PROPERTY, *PEXT2_VOLUME_PROPERTY;

#ifdef __cplusplus
typedef struct _EXT2_VOLUME_PROPERTY2:EXT2_VOLUME_PROPERTY {
#else   // __cplusplus
typedef struct _EXT2_VOLUME_PROPERTY2 {
    EXT2_VOLUME_PROPERTY ;
#endif  // __cplusplus

    /* new volume properties added after version 0.35 */

    /* volume uuid */
    __u8	                    UUID[16];

    /* mount point: driver letter only */
    UCHAR                       DrvLetter;

    /* checking bitmap */
    BOOLEAN                     bCheckBitmap;

    /* global hiding patterns */
    BOOLEAN                     bHidingPrefix;
    BOOLEAN                     bHidingSuffix;
    CHAR                        sHidingPrefix[HIDINGPAT_LEN];
    CHAR                        sHidingSuffix[HIDINGPAT_LEN];

} EXT2_VOLUME_PROPERTY2, *PEXT2_VOLUME_PROPERTY2;

#define EXT2_VPROP3_AUTOMOUNT (1ui64 << 0)
#define EXT2_VPROP3_USERIDS   (1ui64 << 1)

#ifdef __cplusplus
typedef struct _EXT2_VOLUME_PROPERTY3:EXT2_VOLUME_PROPERTY2 {
#else   // __cplusplus
typedef struct _EXT2_VOLUME_PROPERTY3 {
    EXT2_VOLUME_PROPERTY2 ;
#endif  // __cplusplus
    unsigned __int64       Flags2;
    ULONG                  AutoMount:1;
    ULONG                  EIDS:1;
    ULONG                  Reserved1:30;
    USHORT                 uid;
    USHORT                 gid;
    USHORT                 euid;
    USHORT                 egid;
    ULONG                  Reserved2[29];
} EXT2_VOLUME_PROPERTY3, *PEXT2_VOLUME_PROPERTY3;

/* Ext2Fsd driver version and built time */
typedef struct _EXT2_VOLUME_PROPERTY_VERSION {
    ULONG               Magic;
    ULONG               Flags;
    ULONG               Command;
    CHAR                Version[0x1C];
    CHAR                Time[0x20];
    CHAR                Date[0x20];
} EXT2_VOLUME_PROPERTY_VERSION, *PEXT2_VOLUME_PROPERTY_VERSION;

/* performance statistics */
#define EXT2_QUERY_PERFSTAT_MAGIC 'EVPM'
#define EXT2_QUERY_PERFSTAT_VER2  0x8000000

typedef struct _EXT2_QUERY_PERFSTAT {
    ULONG                   Magic;
    ULONG                   Flags;
    ULONG                   Command;
    union {
        EXT2_PERF_STATISTICS_V1 PerfStatV1;
        EXT2_PERF_STATISTICS_V2 PerfStatV2;
    };
} EXT2_QUERY_PERFSTAT, *PEXT2_QUERY_PERFSTAT;

#define EXT2_QUERY_PERFSTAT_SZV1 (FIELD_OFFSET(EXT2_QUERY_PERFSTAT, PerfStatV1) + sizeof(EXT2_PERF_STATISTICS_V1))
#define EXT2_QUERY_PERFSTAT_SZV2 (FIELD_OFFSET(EXT2_QUERY_PERFSTAT, PerfStatV1) + sizeof(EXT2_PERF_STATISTICS_V2))

/* mountpoint management  */
#define EXT2_APP_MOUNTPOINT_MAGIC 'EAMM'
typedef struct _EXT2_MOUNT_POINT {
    ULONG                   Magic;
    ULONG                   Flags;
    ULONG                   Size;
    ULONG                   Command;
    USHORT                  Link[256];
    USHORT                  Name[256];
} EXT2_MOUNT_POINT, *PEXT2_MOUNT_POINT;

#define APP_CMD_ADD_DOS_SYMLINK    0x00000001
#define APP_CMD_DEL_DOS_SYMLINK    0x00000002

/*
 * Disk Management wants to extend or shrink a volume. Ext2Srv waits for such a
 * request, tells which process does the work, and then if it was successful.
 * The input and the output are this structure. Only for administrators.
 */
#define EXT2_APP_RESIZE_MAGIC 'ERSZ'
typedef struct _EXT2_RESIZE_REQUEST {
    ULONG                   Magic;
    ULONG                   Command;
    ULONG                   Id;         /* from APP_CMD_RESIZE_WAIT */
    ULONG                   Value;      /* TOOL: process, DONE: 0 if successful */
    ULONGLONG               Size;       /* in bytes, 0: as big as the volume */
    USHORT                  Name[128];  /* \\Device\\HarddiskVolume... */
} EXT2_RESIZE_REQUEST, *PEXT2_RESIZE_REQUEST;

#define APP_CMD_RESIZE_WAIT        0x00000001
#define APP_CMD_RESIZE_TOOL        0x00000002
#define APP_CMD_RESIZE_DONE        0x00000003

/*
 * Let the shell look at a damaged volume again, so that it asks for the repair.
 * Used by Ext2Srv when a user logs on. Does nothing if the volume isn't damaged.
 * The caller must be an administrator.
 */
#define FSCTL_EXT2_ALERT_DAMAGE \
CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 3010, METHOD_BUFFERED, FILE_ANY_ACCESS)


/* encrypted directories */
#define EXT2_ENCRYPTION_KEY_MAGIC   'EKEY'
#define EXT2_ENCRYPTION_KEY_ADD     0x00000001
#define EXT2_ENCRYPTION_KEY_REMOVE  0x00000002  /* all of them if Identifier is 0 */
#define EXT2_ENCRYPTION_KEY_QUERY   0x00000003  /* is the key named by Identifier there?
                                                   KeySize is its size: 8 (policy of
                                                   version 1) or 16, or 0 to only get
                                                   the number of keys */

typedef struct _EXT2_ENCRYPTION_KEY {
    ULONG                   Magic;
    ULONG                   Command;
    ULONG                   KeySize;        /* 32 to 64 */
    UCHAR                   Key[64];        /* never returned */
    UCHAR                   Identifier[16]; /* returned by ADD */
    ULONG                   Busy;           /* returned by REMOVE: still open,
                                               by QUERY: number of keys */
} EXT2_ENCRYPTION_KEY, *PEXT2_ENCRYPTION_KEY;


/* LUKS volumes: the caller reads the header, asks for the passphrase and finds the key
   of the volume, always in AES-XTS */
#define EXT2_LUKS_MAGIC             'LUKS'
#define EXT2_LUKS_QUERY             0x00000001  /* State and Size of the volume */
#define EXT2_LUKS_READ              0x00000002  /* the header, from Offset, is returned
                                                   after the structure */
#define EXT2_LUKS_UNLOCK            0x00000003  /* only kept if Content is ext: State
                                                   tells if it is unlocked */
#define EXT2_LUKS_LOCK              0x00000004  /* ERROR_SHARING_VIOLATION if files are
                                                   open */

#define EXT2_LUKS_UNLOCK_LVM        0x00000005  /* if Content is LVM: Count EXT2_LUKS_LV then
                                                   Segments EXT2_LUKS_SEGMENT follow. The
                                                   ones with ext become volumes of Windows,
                                                   Count is returned: how many */
#define EXT2_LUKS_OWNER             0x00000006  /* Volume, N of \Device\Ext2LuksVolumeN, is
                                                   returned as for the other commands */

#define EXT2_LUKS_FORCE             0x00000001  /* Flags: lock even if files are open */
#define EXT2_LUKS_READ_ONLY         0x00000002  /* unlock, also for a logical volume */
#define EXT2_LUKS_DISCARD           0x00000004  /* unlock: the header allows TRIM */

#define EXT2_LUKS_NONE              0           /* State: not a LUKS volume */
#define EXT2_LUKS_LOCKED            1
#define EXT2_LUKS_UNLOCKED          2

#define EXT2_LUKS_CONTENT_UNKNOWN   0
#define EXT2_LUKS_CONTENT_EXT       1
#define EXT2_LUKS_CONTENT_XFS       2
#define EXT2_LUKS_CONTENT_REISERFS  3
#define EXT2_LUKS_CONTENT_BTRFS     4
#define EXT2_LUKS_CONTENT_NTFS      5
#define EXT2_LUKS_CONTENT_LVM       6

typedef struct _EXT2_LUKS {
    ULONG                   Magic;
    ULONG                   Command;
    ULONG                   Volume;         /* N of \Device\HarddiskVolumeN */
    ULONG                   Flags;
    ULONG                   State;          /* returned */
    ULONG                   Content;        /* returned by UNLOCK */
    ULONGLONG               Offset;         /* READ: in the volume, UNLOCK: of the data */
    ULONGLONG               Size;           /* UNLOCK: of the data, 0 to the end of the
                                               volume. Returned by QUERY */
    ULONGLONG               Tweak;          /* number of the first sector for XTS, in
                                               units of 512 bytes */
    ULONG                   SectorSize;     /* of the encryption, 512 to 4096 */
    ULONG                   KeySize;        /* 32 or 64 */
    UCHAR                   Key[64];        /* never returned */
    ULONG                   Count;
    ULONG                   Segments;
} EXT2_LUKS, *PEXT2_LUKS;

#define EXT2_LUKS_MAX_LV            64
#define EXT2_LUKS_MAX_SEGMENTS      1024

/* a logical volume (LVM) of the decrypted data, and where its data is there */
typedef struct _EXT2_LUKS_LV {
    CHAR                    Id[32];         /* made by Linux, always the same */
    ULONGLONG               Size;           /* the one of its segments */
    ULONG                   First;          /* segments, in their order */
    ULONG                   Count;
    ULONG                   Flags;          /* EXT2_LUKS_READ_ONLY */
    ULONG                   Reserved;
} EXT2_LUKS_LV, *PEXT2_LUKS_LV;

typedef struct _EXT2_LUKS_SEGMENT {
    ULONGLONG               Offset;
    ULONGLONG               Size;
} EXT2_LUKS_SEGMENT, *PEXT2_LUKS_SEGMENT;


#endif /* _EXT2_COMMON_INCLUDE_ */
