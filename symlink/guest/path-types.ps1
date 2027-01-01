Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class M { [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, int f);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
 static string E(bool b) { return b ? "ok" : "error " + Marshal.GetLastWin32Error(); }
 public static string Mv(string a, string b, int f) { return E(MoveFileExW(a, b, f)); } public static string Ln(string a, string b) { return E(CreateHardLinkW(a, b, IntPtr.Zero)); } }
'@
