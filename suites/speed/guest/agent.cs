using System; using System.IO; using System.IO.Ports; using System.Text; using System.Threading; using System.Diagnostics;
using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
// Runs the commands which the host sends on the serial port, and measures them.
public static class Agent {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool FlushFileBuffers(SafeFileHandle h);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr o);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr o);
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFilePointerEx(SafeFileHandle h, long d, IntPtr n, int m);
  [DllImport("kernel32", SetLastError=true)] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  static SerialPort port; static object wl = new object(); static IntPtr buf;
  static void Say(string s) { s = s.Replace("\r", " ").Replace("\n", " "); lock (wl) port.Write(s + "\n"); }
  [DllImport("ntdll")] static extern int NtSetSystemInformation(int c, ref int v, int n);
  [DllImport("ntdll")] static extern int RtlAdjustPrivilege(int p, bool on, bool thread, out bool old);
  [DllImport("kernel32", SetLastError=true)] static extern bool SetSystemFileCacheSize(IntPtr min, IntPtr max, int f);
  // the memory of the cache is written, then taken back: what is needed again must be read from the disk
  static string Empty() { bool o; var s = ""; foreach (int p in new[] { 5, 13 }) s += RtlAdjustPrivilege(p, true, false, out o).ToString("x") + " "; s += SetSystemFileCacheSize((IntPtr)(-1), (IntPtr)(-1), 0);
    foreach (int c in new[] { 2, 3, 4 }) { int v = c; s += " " + NtSetSystemInformation(80, ref v, 4).ToString("x"); } return s; }
  static Exception Err(string w) { return new Exception(w + " error " + Marshal.GetLastWin32Error()); }
  static SafeFileHandle Open(string f, bool write, bool create, bool nobuf) { var h = CreateFileW(f, write ? 0xC0000000 : 0x80000000, 1, IntPtr.Zero, create ? 2u : 3u, nobuf ? 0x20000080u : 0x80u, IntPtr.Zero); if (h.IsInvalid) throw Err("open " + f); return h; }
  static SafeFileHandle Vol(string l) { var h = CreateFileW(@"\\.\" + l + ":", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h.IsInvalid) throw Err("open volume"); return h; }
  static void Ctl(SafeFileHandle h, string n, uint c) { int r; if (!DeviceIoControl(h, c, null, 0, null, 0, out r, IntPtr.Zero)) throw Err(n); }
  static string Ms(params double[] t) { var s = ""; foreach (var x in t) s += (s == "" ? "" : " ") + x.ToString("0.0", System.Globalization.CultureInfo.InvariantCulture); return s; }
  // whole file, from the start to the end; the time to close it is measured too
  static string Seq(bool write, string f, int mb, int kb, bool nobuf) { var t = Stopwatch.StartNew(); double a; var h = Open(f, write, write, nobuf); int n = kb * 1024, r; long c = (long)mb * 1024 / kb;
    for (long i = 0; i < c; i++) if (!(write ? WriteFile(h, buf, n, out r, IntPtr.Zero) : ReadFile(h, buf, n, out r, IntPtr.Zero)) || r != n) throw Err("transfer " + i); a = t.Elapsed.TotalMilliseconds; h.Close(); return Ms(a, t.Elapsed.TotalMilliseconds); }
  // blocks of 4 KiB anywhere in an existing file
  static string Rnd(bool write, string f, int mb, int count, bool nobuf) { var x = new Random(5); var h = Open(f, write, false, nobuf); int r; var t = Stopwatch.StartNew();
    for (int i = 0; i < count; i++) { SetFilePointerEx(h, (long)x.Next(mb * 256) * 4096, IntPtr.Zero, 0); if (!(write ? WriteFile(h, buf, 4096, out r, IntPtr.Zero) : ReadFile(h, buf, 4096, out r, IntPtr.Zero)) || r != 4096) throw Err("transfer " + i); }
    double a = t.Elapsed.TotalMilliseconds; h.Close(); return Ms(a, t.Elapsed.TotalMilliseconds); }
  static string Small(string op, string d, int count, int size) { int r; var t = Stopwatch.StartNew(); if (op == "create") Directory.CreateDirectory(d);
    for (int i = 0; i < count; i++) { string f = d + "\\file" + i + ".txt"; if (op == "delete") { File.Delete(f); continue; }
      using (var h = Open(f, op == "create", op == "create", false)) if (!(op == "create" ? WriteFile(h, buf, size, out r, IntPtr.Zero) : ReadFile(h, buf, size, out r, IntPtr.Zero)) || r != size) throw Err(f); }
    if (op == "delete") Directory.Delete(d); return Ms(t.Elapsed.TotalMilliseconds); }
  // writes blocks, and leaves the file opened (kb = 0: blocks of 1000 bytes)
  static System.Collections.Generic.List<SafeFileHandle> kept = new System.Collections.Generic.List<SafeFileHandle>();
  static string Keep(string f, int kb, int count) { int n = kb == 0 ? 1000 : kb * 1024, r; var b = new byte[n]; for (int i = 0; i < n; i++) b[i] = (byte)(i * 31 + (i >> 8) + 1); Marshal.Copy(b, 0, buf, n);
    var t = Stopwatch.StartNew(); var h = Open(f, true, true, false); for (int i = 0; i < count; i++) if (!WriteFile(h, buf, n, out r, IntPtr.Zero)) throw Err("write"); kept.Add(h); return Ms(t.Elapsed.TotalMilliseconds); }
  static string Ps(string b64) { var p = new Process(); p.StartInfo = new ProcessStartInfo("powershell.exe", "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + b64) { UseShellExecute = false, RedirectStandardOutput = true }; p.Start(); string o = p.StandardOutput.ReadToEnd(); p.WaitForExit(); return o.Trim(); }
  static string Hotplug(string n) { using (var h = CreateFileW(@"\\.\PhysicalDrive" + n, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { var b = new byte[8]; int r; return DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out r, IntPtr.Zero) ? "MediaRemovable=" + b[4] + " MediaHotplug=" + b[5] + " DeviceHotplug=" + b[6] + " WriteCacheEnableOverride=" + b[7] : "error " + Marshal.GetLastWin32Error(); } }
  // IOCTL_DISK_GET_CACHE_INFORMATION: is the write cache of the disk enabled
  static string Cache(string n) { using (var h = CreateFileW(@"\\.\PhysicalDrive" + n, 0xC0000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { var b = new byte[64]; int r; return DeviceIoControl(h, 0x740D4, null, 0, b, 64, out r, IntPtr.Zero) ? "ReadCacheEnabled=" + b[1] + " WriteCacheEnabled=" + b[2] : "error " + Marshal.GetLastWin32Error(); } }
  static string Do(string[] a) {
    switch (a[0]) {
      case "ping": return "ok";
      case "seqw": return Seq(true, a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "seqr": return Seq(false, a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "rndw": return Rnd(true, a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "rndr": return Rnd(false, a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "small": return Small(a[1], a[2], int.Parse(a[3]), int.Parse(a[4]));
      case "keep": return Keep(a[1], int.Parse(a[3]), int.Parse(a[4]));
      case "closekept": foreach (var h in kept) h.Close(); kept.Clear(); return "ok";
      case "empty": return Empty();
      case "del": File.Delete(a[1]); return "ok";
      case "flush": { var t = Stopwatch.StartNew(); using (var h = Vol(a[1])) if (!FlushFileBuffers(h)) throw Err("flush"); return Ms(t.Elapsed.TotalMilliseconds); }
      case "dismount": using (var h = Vol(a[1])) { FlushFileBuffers(h); Ctl(h, "lock", 0x90018); Ctl(h, "dismount", 0x90020); return "ok"; }
      case "format": return new DriveInfo(a[1]).DriveFormat;
      case "hotplug": return Hotplug(a[1]) + " | " + Cache(a[1]);
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    buf = VirtualAlloc(IntPtr.Zero, (IntPtr)(4 << 20), 0x3000, 4); var x = new byte[4 << 20]; new Random(1).NextBytes(x); Marshal.Copy(x, 0, buf, x.Length);
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
