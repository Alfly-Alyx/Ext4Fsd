// ResizeVolume.cpp : makes a volume bigger or smaller
//

#include "stdafx.h"
#include "ext2mgr.h"
#include "ResizeEngine.h"
#include "ResizeVolume.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

#define MEGABYTE        (1024 * 1024)

#define WM_RESIZE_STEP  (WM_APP + 1)
#define WM_RESIZE_DONE  (WM_APP + 2)

class CResizeVolume : public CDialog
{
public:
    CResizeVolume(CWnd *pParent, CHAR drvLetter);
    enum { IDD = IDD_RESIZE_VOLUME };

protected:
    EXT2_RESIZE     m_Resize;
    ULONGLONG       m_Size;         /* 0 while only the sizes are read */
    BOOL            m_bBusy;

    void Start(ULONGLONG Size);
    void Status(LPCTSTR Text) { SetDlgItemText(IDC_RESIZE_STATUS, Text); }
    static UINT Worker(LPVOID Context);
    static void StepText(void *Context, const char *Text);

    virtual BOOL OnInitDialog();
    virtual void OnOK();
    virtual void OnCancel();
    afx_msg void OnLargest();
    afx_msg BOOL OnQueryEndSession();
    afx_msg LRESULT OnStep(WPARAM, LPARAM Text);
    afx_msg LRESULT OnDone(WPARAM rc, LPARAM);
    DECLARE_MESSAGE_MAP()
};

BEGIN_MESSAGE_MAP(CResizeVolume, CDialog)
    ON_BN_CLICKED(IDC_RESIZE_LARGEST, OnLargest)
    ON_WM_QUERYENDSESSION()
    ON_MESSAGE(WM_RESIZE_STEP, OnStep)
    ON_MESSAGE(WM_RESIZE_DONE, OnDone)
END_MESSAGE_MAP()

CResizeVolume::CResizeVolume(CWnd *pParent, CHAR drvLetter)
    : CDialog(CResizeVolume::IDD, pParent)
{
    memset(&m_Resize, 0, sizeof(m_Resize));
    m_Resize.Letter = (CHAR)toupper((UCHAR)drvLetter);
    m_Resize.Step = StepText;
    m_Resize.Context = this;
    m_Size = 0;
    m_bBusy = FALSE;
}

/* the thread: the window has to be drawn meanwhile */
UINT CResizeVolume::Worker(LPVOID Context)
{
    CResizeVolume   *Dialog = (CResizeVolume *)Context;
    BOOL            rc;

    if (Dialog->m_Size) {
        rc = Ext2ResizeRun(&Dialog->m_Resize, Dialog->m_Size);
    } else {
        rc = Ext2ResizeQuery(&Dialog->m_Resize);
    }
    ::PostMessage(Dialog->m_hWnd, WM_RESIZE_DONE, rc, 0);
    return 0;
}

/* only texts that never change are given here */
void CResizeVolume::StepText(void *Context, const char *Text)
{
    ::PostMessage(((CResizeVolume *)Context)->m_hWnd, WM_RESIZE_STEP, 0,
                  (LPARAM)Text);
}

LRESULT CResizeVolume::OnStep(WPARAM, LPARAM Text)
{
    Status((LPCTSTR)Text);
    return 0;
}

void CResizeVolume::Start(ULONGLONG Size)
{
    m_Size = Size;
    m_bBusy = TRUE;
    GetDlgItem(IDOK)->EnableWindow(FALSE);
    GetDlgItem(IDCANCEL)->EnableWindow(FALSE);
    GetDlgItem(IDC_RESIZE_LARGEST)->EnableWindow(FALSE);
    GetDlgItem(IDC_RESIZE_SIZE)->EnableWindow(FALSE);
    if (!AfxBeginThread(Worker, this)) {
        m_bBusy = FALSE;
        GetDlgItem(IDCANCEL)->EnableWindow(TRUE);
        Status("There is not enough memory.");
    }
}

BOOL CResizeVolume::OnInitDialog()
{
    CString text;

    CDialog::OnInitDialog();
    text.Format("Change the size of drive %c:", m_Resize.Letter);
    SetWindowText(text);
    Status("Reading the sizes...");
    Start(0);
    return TRUE;
}

LRESULT CResizeVolume::OnDone(WPARAM rc, LPARAM)
{
    CString text;
    BOOL    changed = m_Size != 0;

    m_bBusy = FALSE;
    GetDlgItem(IDCANCEL)->EnableWindow(TRUE);

    if (!rc && !changed) {
        Status("");
        MessageBox(m_Resize.Message, NULL, MB_OK | MB_ICONSTOP);
        EndDialog(IDCANCEL);
        return 0;
    }

    text.Format("%I64u MB", m_Resize.FsSize / MEGABYTE);
    SetDlgItemText(IDC_RESIZE_CURRENT, text);
    if (m_Resize.FsMinimum) {
        text.Format("about %I64u MB",
                    (m_Resize.FsMinimum + MEGABYTE - 1) / MEGABYTE);
    } else {
        text = "not known";
    }
    SetDlgItemText(IDC_RESIZE_MINIMUM, text);
    text.Format("%I64u MB", m_Resize.Maximum / MEGABYTE);
    SetDlgItemText(IDC_RESIZE_MAXIMUM, text);

    if (changed) {
        /* the new minimum is not known, the window is opened again for more */
        Status(rc ? "The size was changed." : "The size was not changed.");
        MessageBox(rc ? "The size was changed." : m_Resize.Message, NULL,
                   MB_OK | (rc ? MB_ICONINFORMATION : MB_ICONSTOP));
        EndDialog(rc ? IDOK : IDCANCEL);
        return 0;
    }

    text.Format("%I64u", m_Resize.VolumeSize / MEGABYTE);
    SetDlgItemText(IDC_RESIZE_SIZE, text);
    GetDlgItem(IDOK)->EnableWindow(TRUE);
    GetDlgItem(IDC_RESIZE_LARGEST)->EnableWindow(TRUE);
    GetDlgItem(IDC_RESIZE_SIZE)->EnableWindow(TRUE);
    if (!m_Resize.HasPartition) {
        Status("Only the filesystem can be changed: this volume is not a "
               "partition of its own.");
    } else if (m_Resize.Maximum == m_Resize.VolumeSize) {
        Status("There is no free space directly after this partition, it "
               "can only be made smaller.");
    } else {
        Status("");
    }
    return 0;
}

void CResizeVolume::OnLargest()
{
    CString text;

    text.Format("%I64u", m_Resize.Maximum / MEGABYTE);
    SetDlgItemText(IDC_RESIZE_SIZE, text);
}

void CResizeVolume::OnOK()
{
    CString     text;
    ULONGLONG   Size;

    if (m_bBusy) {
        return;
    }
    GetDlgItemText(IDC_RESIZE_SIZE, text);
    Size = _strtoui64(text, NULL, 10) * MEGABYTE;
    if (Size == m_Resize.Maximum / MEGABYTE * MEGABYTE) {
        Size = m_Resize.Maximum;
    }
    if (Size == 0 || Size > m_Resize.Maximum || Size < m_Resize.FsMinimum) {
        MessageBox("Enter a size between the smallest and the largest one.",
                   NULL, MB_OK | MB_ICONEXCLAMATION);
        return;
    }
    text = "The drive can't be used while its size is changed. Close all "
           "files and windows of this drive first.\n\n";
    if (Size < m_Resize.VolumeSize) {
        text += "Files at the end of the drive are moved, this can take a "
                "long time. ";
    }
    text += "Copy your important files to another disk before you continue. "
            "Don't switch off the computer or remove the disk.\n\nContinue?";
    if (MessageBox(text, NULL, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) !=
        IDYES) {
        return;
    }
    Start(Size);
}

void CResizeVolume::OnCancel()
{
    if (!m_bBusy) {
        CDialog::OnCancel();
    }
}

BOOL CResizeVolume::OnQueryEndSession()
{
    return !m_bBusy;
}

void Ext2ResizeDrive(CWnd *pParent, CHAR drvLetter)
{
    CResizeVolume Dialog(pParent, drvLetter);

    Dialog.DoModal();
}

static void PrintLine(const char *Text)
{
    HANDLE  Output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD   Bytes;

    if (Output && Output != INVALID_HANDLE_VALUE) {
        WriteFile(Output, Text, (DWORD)strlen(Text), &Bytes, NULL);
        WriteFile(Output, "\r\n", 2, &Bytes, NULL);
    }
}

static void PrintStep(void *, const char *Text)
{
    PrintLine(Text);
}

int Ext2ResizeSilent(CHAR drvLetter, const char *Size)
{
    EXT2_RESIZE Resize;
    CString     text;
    ULONGLONG   Wanted = 0;
    char        *End;

    memset(&Resize, 0, sizeof(Resize));
    Resize.Letter = (CHAR)toupper((UCHAR)drvLetter);
    Resize.Step = PrintStep;

    if (_stricmp(Size, "max") != 0) {
        Wanted = _strtoui64(Size, &End, 10) * MEGABYTE;
        if (Wanted == 0 || *End) {
            PrintLine("The size is a number of MB, or \"max\".");
            return 2;
        }
    }
    if (!Ext2ResizeQuery(&Resize) || !Ext2ResizeRun(&Resize, Wanted)) {
        PrintLine(Resize.Message);
        return 1;
    }
    text.Format("partition %I64u MB, filesystem %I64u MB",
                Resize.VolumeSize / MEGABYTE, Resize.FsSize / MEGABYTE);
    PrintLine(text);
    return 0;
}
