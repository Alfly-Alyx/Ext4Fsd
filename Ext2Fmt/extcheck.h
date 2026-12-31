/*
 * extcheck.h: a test that is done before e2fsck repairs a volume.
 */

#ifndef _EXTCHECK_H_
#define _EXTCHECK_H_

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Tells why e2fsck should not repair a volume, NULL if it can. Volume is a
 * handle with the right to read, and has a superblock in the normal place. NULL
 * is also returned if this can't be decided.
 */
const char *ExtRepairProblem(HANDLE Volume);

#ifdef __cplusplus
}
#endif

#endif /* _EXTCHECK_H_ */
