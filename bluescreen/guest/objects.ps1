# number of kernel objects of the types Device and File
Add-Type @'
using System; using System.Runtime.InteropServices;
public class O {
  [DllImport("ntdll")] static extern int NtQueryObject(IntPtr h, int c, IntPtr b, int l, out int r);
  public static string Count() {
    int n = 1 << 20, r; IntPtr b = Marshal.AllocHGlobal(n); int s = NtQueryObject(IntPtr.Zero, 3, b, n, out r); if (s != 0) return "error " + s.ToString("x");
    int k = Marshal.ReadInt32(b); long p = b.ToInt64() + 8; string o = "";
    for (int i = 0; i < k; i++) {
      int len = (ushort)Marshal.ReadInt16((IntPtr)p), max = (ushort)Marshal.ReadInt16((IntPtr)(p + 2)); string t = Marshal.PtrToStringUni(Marshal.ReadIntPtr((IntPtr)(p + 8)), len / 2);
      if (t == "Device" || t == "File") o += t + "=" + Marshal.ReadInt32((IntPtr)(p + 16)) + " ";
      p += 0x68 + ((max + 7) & ~7);
    }
    return o;
  }
}
'@
[O]::Count()
