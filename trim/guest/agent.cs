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
  static string Hotplug(string n) { using (var h = CreateFileW(@"\\.\PhysicalDrive" + n, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { var b = new byte[8]; int r; return DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out r, IntPtr.Zero) ? "MediaRemovable=" + b[4] + " MediaHotplug=" + b[5] + " DeviceHotplug=" + b[6] : "error " + Marshal.GetLastWin32Error(); } }
  [DllImport("advapi32", SetLastError=true)] static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
  [DllImport("advapi32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool LookupPrivilegeValueW(string s, string n, out long l);
  [StructLayout(LayoutKind.Sequential, Pack=4)] struct Priv { public int Count; public long Luid; public int Attr; }
  [DllImport("advapi32", SetLastError=true)] static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref Priv n, int l, IntPtr p, IntPtr r);
  static void Privilege() { IntPtr t; OpenProcessToken(Process.GetCurrentProcess().Handle, 0x28, out t); var p = new Priv { Count = 1, Attr = 2 }; LookupPrivilegeValueW(null, "SeManageVolumePrivilege", out p.Luid); AdjustTokenPrivileges(t, false, ref p, 0, IntPtr.Zero, IntPtr.Zero); if (Marshal.GetLastWin32Error() != 0) throw new Exception("privilege error " + Marshal.GetLastWin32Error()); }
  // FSCTL_EXT2_TRIM_FREE_SPACE on the whole volume, by slices
  static long TrimAll(SafeFileHandle h, long total, long slice) { long at = 0, sum = 0; while (at < total) { var i = new byte[24]; var o = new byte[16]; int r; BitConverter.GetBytes(at).CopyTo(i, 0); BitConverter.GetBytes(slice).CopyTo(i, 8);
      if (!DeviceIoControl(h, 0x92EE0, i, 24, o, 16, out r, IntPtr.Zero)) throw new Exception("error " + Marshal.GetLastWin32Error() + " at " + at); long n = BitConverter.ToInt64(o, 0); if (n <= at) throw new Exception("no progress at " + at); at = n; sum += BitConverter.ToInt64(o, 8); } return sum; }
  static string Trim(string l, int sec, long slice) { Privilege(); var d = new DriveInfo(l); long bs; uint a, b, c, e; GetDiskFreeSpaceW(l + ":\\", out a, out b, out c, out e); bs = (long)a * b;
    var end = DateTime.Now.AddSeconds(sec); int runs = 0; long sum = 0, worst = 0; using (var h = Vol(l)) do { var w = Stopwatch.StartNew(); sum = TrimAll(h, d.TotalSize / bs, slice); runs++; worst = Math.Max(worst, w.ElapsedMilliseconds); if (sec > 0) Thread.Sleep(700); } while (DateTime.Now < end);
    return "runs=" + runs + " longest=" + worst + "ms, last: trimmed=" + sum * bs + " free=" + d.TotalFreeSpace; }
  [DllImport("kernel32", CharSet=CharSet.Unicode)] static extern bool GetDiskFreeSpaceW(string r, out uint a, out uint b, out uint c, out uint d);
  static string Do(string[] a) {
    switch (a[0]) {
      case "ping": return "ok";
      case "bat": using (var f = new FileStream(a[1], FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) { var b = new byte[65536]; f.Position = 192 << 10; f.Read(b, 0, 65536); int k = BitConverter.ToInt32(b, 8); var id = new Guid("2DC27766-F623-4200-9D64-115E9BFD4A08"); var g = new byte[16];
          for (int i = 0; i < k; i++) { Array.Copy(b, 16 + 32 * i, g, 0, 16); if (new Guid(g) != id) continue; var n = new int[8]; int m = Math.Min(65536, BitConverter.ToInt32(b, 16 + 32 * i + 24)); f.Position = BitConverter.ToInt64(b, 16 + 32 * i + 16); f.Read(b, 0, m); int c = Math.Min(m / 8, int.Parse(a[2]));
            for (int j = 0; j < c; j++) n[b[8 * j] & 7]++; return n[6] + " of " + c + " in use (not present " + n[0] + ", undefined " + n[1] + ", zero " + n[2] + ", unmapped " + n[3] + ", partial " + n[7] + ")"; } return "no BAT"; }
      case "image": using (var h = CreateFileW(@"\\.\PhysicalDrive" + a[1], 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) using (var d = new FileStream(h, FileAccess.ReadWrite, 65536)) using (var f = File.OpenRead(a[2])) {
          var b = new byte[65544]; int n = 0; while (f.Read(b, 0, 65544) == 65544) { d.Position = BitConverter.ToInt64(b, 0); var c = new byte[65536]; Array.Copy(b, 8, c, 0, 65536); d.Write(c, 0, 65536); n++; } d.Flush(true); return n + " pieces"; }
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
      case "trim": return Trim(a[1], int.Parse(a[2]), long.Parse(a[3]));
      case "hotplug": return Hotplug(a[1]);
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
