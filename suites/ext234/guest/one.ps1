param($what)
$T = 'C:\t'; . $T\note.ps1
trap { Note "ERROR $_"; exit 1 }
if ($what -eq 'dismount') {
  Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class V { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, IntPtr o, int ol, out int r, IntPtr ov);
 [DllImport("kernel32", SetLastError=true)] static extern bool FlushFileBuffers(SafeFileHandle h);
 public static string Go() { using (var h = CreateFileW(@"\\.\X:", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error(); int r; string o = "";
  o += FlushFileBuffers(h) ? "flush ok" : "flush error " + Marshal.GetLastWin32Error();
  o += DeviceIoControl(h, 0x90018, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero) ? ", lock ok" : ", lock error " + Marshal.GetLastWin32Error();
  o += DeviceIoControl(h, 0x90020, IntPtr.Zero, 0, IntPtr.Zero, 0, out r, IntPtr.Zero) ? ", dismount ok" : ", dismount error " + Marshal.GetLastWin32Error(); return o; } } }
'@
  Note "dismount: $([V]::Go())"
  'select volume X', 'remove letter=X' | Set-Content $T\dp2.txt; diskpart /s $T\dp2.txt | Out-Null; exit 0
}
$i = New-Object IO.DriveInfo X; Note "file system $($i.DriveFormat), label $($i.VolumeLabel), size $($i.TotalSize)"
. $T\suite-ext234.ps1
if ($what -eq 'E4BIG') { if (Test-Path $T\fixed) { Essai-Grand -Ecrire } else { Essai-Grand } } elseif ($what -eq 'E2NEW') { Essai-Creations } elseif ($what -eq 'E4RUN') { . $T\run.ps1 } else { Essai-Dossier }
