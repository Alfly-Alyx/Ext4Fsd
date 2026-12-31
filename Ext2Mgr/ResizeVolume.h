// ResizeVolume.h : makes a volume bigger or smaller
//

#ifndef _RESIZE_VOLUME_INCLUDE_
#define _RESIZE_VOLUME_INCLUDE_

// "Ext2Mgr /resize X:", used by the right-click menu of the Explorer, and
// the menus of Ext2Mgr
void Ext2ResizeDrive(CWnd *pParent, CHAR drvLetter);

// "Ext2Mgr /resize X: SIZE", without a window. SIZE is in MB, or "max".
// Returns the exit code of the program, 0 if the size was changed.
int Ext2ResizeSilent(CHAR drvLetter, const char *Size);

#endif // _RESIZE_VOLUME_INCLUDE_
