# Tests under Windows Server 2022

One directory for each test, with its workflow in `.github/workflows`. A push only
starts the tests whose directory or workflow has changed. Take the last version of
this branch before you push, and only change the directory of your test. Put
`[skip ci]` in the message of a commit that must not start anything.

| Directory | Test |
|---|---|
| `install` | the commands of INSTALL.md and INSTALL.fr.md, typed as they are: installation, update, removal |
| `batch` | all the tests of `batch/plan.txt` on one version of the driver, several on each machine; starts when `batch/version.txt` changes |
| `build` | compiles the branches of `build/refs.txt`, nothing is kept |
| `bluescreen` | disks set online, formatted again and removed, blue screens of issues 97 and 107 |
| `defrag` | Ext2Defrag, the automatic task, cuts while files are moved |
| `journal` | journal of ext3 and ext4, cuts, USB key that is reset |
| `trim` | TRIM of the freed blocks, cuts, unplugs, a file written on the volume while a TRIM is held |
| `unplug` | USB key removed after it was dismounted, compared with NTFS |
| `write-error` | disk that refuses to write |
| `symlink` | symbolic links, junctions, hard links |
| `ea` | extended attributes written by Windows and by Linux, compared with NTFS |
| `leak` | memory kept by the driver, Ext2Srv and Ext2Mgr after repeated operations and removals, compared with NTFS |
