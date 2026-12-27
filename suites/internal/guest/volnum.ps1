param($dev)   # disk number of a volume device
if (!('VN' -as [type])) { Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public static class VN { [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 [DllImport("kernel32")] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, byte[] o, int ol, out int r, IntPtr ov);
 public static int Go(string d) { using (var h = CreateFileW(@"\\?\GLOBALROOT" + d, 0, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return -1; var b = new byte[12]; int r; return DeviceIoControl(h, 0x2D1080, IntPtr.Zero, 0, b, 12, out r, IntPtr.Zero) ? BitConverter.ToInt32(b, 4) : -1; } } }
'@ }
[VN]::Go($dev)
