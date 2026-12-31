using System; using System.ComponentModel; using System.IO; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
public class Raw : IDisposable {
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, IntPtr i, int il, byte[] o, int ol, out int n, IntPtr v);
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFilePointerEx(SafeFileHandle h, long d, IntPtr n, uint m);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int l, out int n, IntPtr o);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int l, out int n, IntPtr o);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr s, uint t, uint p);
  SafeFileHandle h; IntPtr buf = VirtualAlloc(IntPtr.Zero, (IntPtr)(1<<20), 0x3000, 4); public int Error; public static int Step = 512;
  public Raw(string path, bool write) { h = CreateFileW(path, write ? 0xC0000000u : 0x80000000u, 3, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); if (h.IsInvalid) throw new Win32Exception(); }
  public int Ctl(uint code, byte[] o) { int n; return DeviceIoControl(h, code, IntPtr.Zero, 0, o, o == null ? 0 : o.Length, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public int LockDismount() { int e = 0; for (int i = 0; i < 25; i++) { e = Ctl(0x90018, null); if (e == 0) break; System.Threading.Thread.Sleep(200); } return e != 0 ? e : Ctl(0x90020, null); }
  public long Length() { byte[] b = new byte[8]; int e = Ctl(0x7405C, b); if (e != 0) throw new Win32Exception(e); return BitConverter.ToInt64(b, 0); }
  public byte[] Read(long off, int len) { int n; SetFilePointerEx(h, off, IntPtr.Zero, 0); if (!ReadFile(h, buf, len, out n, IntPtr.Zero) || n != len) { Error = Marshal.GetLastWin32Error(); return null; } byte[] b = new byte[len]; Marshal.Copy(buf, b, 0, len); return b; }
  public int Write(long off, int len, byte v) { byte[] b = new byte[len]; for (int i = 0; i < len; i++) b[i] = v; Marshal.Copy(b, 0, buf, len); int n; SetFilePointerEx(h, off, IntPtr.Zero, 0); return WriteFile(h, buf, len, out n, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public void Put(long off, byte[] b) { int n; Marshal.Copy(b, 0, buf, b.Length); SetFilePointerEx(h, off, IntPtr.Zero, 0); if (!WriteFile(h, buf, b.Length, out n, IntPtr.Zero) || n != b.Length) throw new Win32Exception(); }
  static bool All(byte[] b, byte v) { foreach (byte x in b) if (x != v) return false; return true; }
  // write v everywhere; report ranges that are refused or read back different
  public void Scan(byte v) {
    long size = Length(); long start = -1; string last = "";
    for (long o = 0; o < size; o += 65536) {
      int l = (int)Math.Min(65536, size - o);
      string s = State(o, l, v);
      if (s == "ok" && last == "ok") continue;
      if (s == "ok") { Report(ref start, ref last, o, "ok"); continue; }
      for (int k = 0; k < l; k += Step) Report(ref start, ref last, o + k, State(o + k, Step, v));
    }
    Report(ref start, ref last, size, "end");
  }
  string State(long o, int l, byte v) { int e = Write(o, l, v); byte[] b = Read(o, l); return (e != 0 ? "write error " + e + " " : "") + (b == null ? "read error " + Error : All(b, v) ? (e != 0 ? "" : "ok") : All(b, 0) ? "reads zero" : "reads other"); }
  void Report(ref long start, ref string last, long o, string s) { if (s == last) return; if (last != "" && last != "ok") Console.WriteLine("  bytes {0}..{1} ({2}): {3}", start, o, o - start, last); start = o; last = s; }
  public void Dispose() { h.Dispose(); }
}
