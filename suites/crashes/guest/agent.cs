using System; using System.IO; using System.IO.Ports; using System.Text; using System.Threading; using System.Diagnostics; using System.Collections.Generic;
using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
// Runs the commands which the host sends on the serial port, each in its own thread, so that a blocked one does not stop the others.
public static class Agent {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool FlushFileBuffers(SafeFileHandle h);
  static SerialPort port; static object wl = new object(); static Dictionary<string, FileStream> open = new Dictionary<string, FileStream>();
  static void Say(string s) { s = s.Replace("\r", " ").Replace("\n", " "); lock (wl) port.Write(s + "\n"); }
  // same formula as in run.py
  public static byte[] Data(int seed, int n) { var b = new byte[n]; for (int i = 0; i < n; i++) b[i] = (byte)(i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)); return b; }
  static bool Same(byte[] x, byte[] y) { if (x.Length != y.Length) return false; for (int i = 0; i < x.Length; i++) if (x[i] != y[i]) return false; return true; }
  static SafeFileHandle Vol(string l) { var h = CreateFileW(@"\\.\" + l + ":", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h.IsInvalid) throw new Exception("open volume error " + Marshal.GetLastWin32Error()); return h; }
  static string Io(SafeFileHandle h, string n, uint c) { int r; return DeviceIoControl(h, c, null, 0, null, 0, out r, IntPtr.Zero) ? n + " ok" : n + " error " + Marshal.GetLastWin32Error(); }
  static string Flush(string l) { using (var h = Vol(l)) return FlushFileBuffers(h) ? "ok" : "error " + Marshal.GetLastWin32Error(); }
  static string Write(string f, int seed, int n, string mode) { var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite); s.Write(Data(seed, n), 0, n);
    if (mode == "keep") { s.Flush(true); lock (open) open[f] = s; } else s.Close(); return "ok"; }
  static string Load(string d, int sec, int nt, bool flushVol) {
    long ops = 0, bad = 0; double worst = 0; var err = new List<string>(); var end = DateTime.Now.AddSeconds(sec); var ts = new List<Thread>();
    for (int t = 0; t < nt; t++) { int id = t; var th = new Thread(() => { var r = new Random(id); string rep = d + "\\t" + id; int i = 0, row = 0; try { Directory.CreateDirectory(rep); } catch (Exception e) { lock (err) err.Add(e.Message); }
        while (DateTime.Now < end && row < 20) { var t0 = DateTime.Now; try { string f = rep + "\\f" + (i % 12) + ".bin"; int g = id * 100000 + i, n = r.Next(1, 120000);
            using (var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite)) { var b = Data(g, n); s.Write(b, 0, n / 2); if (i % 3 == 0) s.Flush(true); s.Write(b, n / 2, n - n / 2); if (i % 5 == 0) s.Flush(true); }
            if (!Same(File.ReadAllBytes(f), Data(g, n))) Interlocked.Increment(ref bad);
            if (i % 4 == 1) File.Delete(f); if (i % 7 == 2) { string z = rep + "\\r.bin"; if (File.Exists(z)) File.Delete(z); if (File.Exists(f)) File.Move(f, z); }
            if (flushVol && id == 0 && i % 6 == 0) Flush(d.Substring(0, 1)); Interlocked.Increment(ref ops); row = 0; } catch (Exception e) { row++; lock (err) err.Add(e.Message); }
          i++; var ms = (DateTime.Now - t0).TotalMilliseconds; lock (err) if (ms > worst) worst = ms; } }); th.IsBackground = true; th.Start(); ts.Add(th); }
    int stuck = 0; foreach (var th in ts) if (!th.Join(Math.Max(1, (int)(end.AddSeconds(60) - DateTime.Now).TotalMilliseconds))) stuck++;
    lock (err) return "rounds=" + ops + " wrong=" + bad + " stuck threads=" + stuck + " longest=" + (int)worst + "ms errors=" + err.Count + (err.Count > 0 ? " first: " + err[0] : ""); }
  static string Small(string d, int n) { Directory.CreateDirectory(d); var b = Data(7, 2000); var t = DateTime.Now; string e1 = "", e2 = ""; int bad = 0, lost = 0;
    for (int i = 0; i < n; i++) try { File.WriteAllBytes(d + "\\p" + i, b); } catch (Exception e) { if (bad++ == 0) e1 = " first: " + e.Message; } int ms = (int)(DateTime.Now - t).TotalMilliseconds;
    for (int i = 0; i < n; i++) try { if (!Same(File.ReadAllBytes(d + "\\p" + i), b)) throw new Exception("wrong data p" + i); } catch (Exception e) { if (lost++ == 0) e2 = " first: " + e.Message; }
    return n + " files in " + ms + " ms, failed=" + bad + e1 + ", not read back=" + lost + e2 + ", listed=" + Directory.GetFiles(d).Length; }
  static string Ps(string b64) { var p = new Process(); p.StartInfo = new ProcessStartInfo("powershell.exe", "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + b64) { UseShellExecute = false, RedirectStandardOutput = true }; p.Start(); string o = p.StandardOutput.ReadToEnd(); p.WaitForExit(); return o.Trim(); }
  [DllImport("kernel32", SetLastError=true)] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr ov);
  [DllImport("ntdll")] static extern int NtQueryEaFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n, bool one, IntPtr l, int ln, IntPtr i, bool restart);
  [DllImport("ntdll")] static extern int NtQueryInformationFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n, int c);
  // one read of the whole file, not through the cache
  static string Direct(string f, int seed, int n) { using (var h = CreateFileW(f, 0x80000000, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error();
      IntPtr p = VirtualAlloc(IntPtr.Zero, (IntPtr)n, 0x3000, 4); int r; if (!ReadFile(h, p, n, out r, IntPtr.Zero)) return "read error " + Marshal.GetLastWin32Error(); var b = new byte[r]; Marshal.Copy(p, b, 0, r); return Same(b, Data(seed, n)) ? "same" : "DIFFERENT"; } }
  // what Explorer asks : size of the extended attributes, then the attributes
  static string Ea(string d, int max) { int n = 0, e1 = 0, e2 = 0; foreach (var f in Directory.GetFiles(d)) { if (n >= max) break; using (var h = CreateFileW(f, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error(); var io = new IntPtr[2]; var b = new byte[4096];
      if (NtQueryInformationFile(h, io, b, 4, 7) < 0) e1++; int s = NtQueryEaFile(h, io, b, b.Length, false, IntPtr.Zero, 0, IntPtr.Zero, true); if (s != 0) e2 = s; n++; } } return n + " files, failed sizes " + e1 + ", last status " + e2.ToString("X"); }
  static string Touch(string d, int max) { int n = 0; foreach (var f in Directory.GetFiles(d)) { if (n >= max) break; File.SetLastWriteTimeUtc(f, new DateTime(2020, 1, 1).AddSeconds(n)); n++; } return n + " files"; }
  static string Hotplug(string n) { using (var h = CreateFileW(@"\\.\PhysicalDrive" + n, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { var b = new byte[8]; int r; return DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out r, IntPtr.Zero) ? "MediaRemovable=" + b[4] + " MediaHotplug=" + b[5] + " DeviceHotplug=" + b[6] : "error " + Marshal.GetLastWin32Error(); } }
  static string Do(string[] a) {
    switch (a[0]) {
      case "ping": return "ok";
      case "write": return Write(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4]);
      case "close": { FileStream s; lock (open) { s = open[a[1]]; open.Remove(a[1]); } s.Close(); return "ok"; }
      case "read": return Same(File.ReadAllBytes(a[1]), Data(int.Parse(a[2]), int.Parse(a[3]))) ? "same" : "DIFFERENT";
      case "mkdir": Directory.CreateDirectory(a[1]); return "ok";
      case "exists": return Directory.Exists(a[1] + ":\\") ? "yes" : "no";
      case "format": return new DriveInfo(a[1]).DriveFormat;
      case "flush": return Flush(a[1]);
      case "dismount": using (var h = Vol(a[1])) { string o = Io(h, "lock", 0x90018); return o + ", " + Io(h, "dismount", 0x90020); }
      case "load": return Load(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "small": return Small(a[1], int.Parse(a[2]));
      case "direct": return Direct(a[1], int.Parse(a[2]), int.Parse(a[3]));
      case "ea": return Ea(a[1], int.Parse(a[2]));
      case "touch": return Touch(a[1], int.Parse(a[2]));
      case "list": return Directory.GetFileSystemEntries(a[1]).Length + " entries";
      case "hotplug": return Hotplug(a[1]);
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
