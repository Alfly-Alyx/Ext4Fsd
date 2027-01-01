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
  public static string Flush(string l) { using (var h = Vol(l)) return FlushFileBuffers(h) ? "ok" : "error " + Marshal.GetLastWin32Error(); }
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
  static string Sha(string f) { using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 65536)) using (var h = System.Security.Cryptography.SHA256.Create()) return BitConverter.ToString(h.ComputeHash(s)).Replace("-", "").ToLower(); }
  static string Hashes(string d) { var b = new StringBuilder(); foreach (var f in Directory.GetFiles(d, "*", SearchOption.AllDirectories)) { string h; try { h = Sha(f).Substring(0, 16); } catch (Exception e) { h = e.GetType().Name; } b.Append(f.Substring(d.Length)).Append('=').Append(h).Append('*'); } return b.ToString(); }
  [DllImport("advapi32", SetLastError=true)] static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
  [DllImport("advapi32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool LookupPrivilegeValueW(string s, string n, out long l);
  [StructLayout(LayoutKind.Sequential, Pack=4)] struct TP { public int n; public long luid; public int attr; }
  [DllImport("advapi32", SetLastError=true)] static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref TP n, int l, IntPtr o, IntPtr r);
  static void Privilege() { IntPtr t; OpenProcessToken(Process.GetCurrentProcess().Handle, 0x28, out t); var p = new TP { n = 1, attr = 2 }; LookupPrivilegeValueW(null, "SeManageVolumePrivilege", out p.luid); AdjustTokenPrivileges(t, false, ref p, 0, IntPtr.Zero, IntPtr.Zero); }
  // moves random parts of random files to random places
  static string Shuffle(string l, string d, int sec, int nt, bool big) { Privilege(); long tried = 0, moved = 0, blocks = 0; var errs = new SortedDictionary<int, int>(); var files = new List<string>(); foreach (var x in new[] { "big", "deep" }) files.AddRange(Directory.GetFiles(d + x)); if (!big) { var s = Directory.GetFiles(d + "small"); for (int i = 0; i < s.Length && i < 200; i++) files.Add(s[i]); }
    string sv = d + "System Volume Information"; if (Directory.Exists(sv)) for (int i = 0; i < 4; i++) files.AddRange(Directory.GetFiles(sv, "FVE2*")); var end = DateTime.Now.AddSeconds(sec); var ts = new List<Thread>(); double worst = 0; string fatal = ""; int denied = 0;
    for (int t = 0; t < nt; t++) { int id = t; var th = new Thread(() => { try { var r = new Random(77 + id); using (var v = Vol(l)) { byte[] map = null; int round = 0; while (DateTime.Now < end) {
        if (round++ % 20 == 0) { var o = new byte[2 << 20]; int n; if (!DeviceIoControl(v, 0x9006F, new byte[8], 8, o, o.Length, out n, IntPtr.Zero)) { int le = Marshal.GetLastWin32Error(); if (le == 5 && denied++ < 50) { Thread.Sleep(100); round--; continue; } fatal = "bitmap error " + le + " denied=" + denied; return; } map = o; }
        long total = BitConverter.ToInt64(map, 8); string f = files[r.Next(files.Count)]; using (var h = CreateFileW(f, 0x100080, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero)) { if (h.IsInvalid) continue;
          var p = new byte[65536]; int got; if (!DeviceIoControl(h, 0x90073, new byte[8], 8, p, p.Length, out got, IntPtr.Zero)) { int e0 = Marshal.GetLastWin32Error(); if (e0 != 234) continue; }
          int cnt = BitConverter.ToInt32(p, 0); if (cnt == 0) continue; cnt = Math.Min(cnt, (p.Length - 16) / 16); int k = r.Next(cnt); long from = k == 0 ? BitConverter.ToInt64(p, 8) : BitConverter.ToInt64(p, 16 * k); if (BitConverter.ToInt64(p, 16 * k + 24) == -1) continue;
          long until = BitConverter.ToInt64(p, 16 * Math.Min(cnt - 1, k + r.Next(4)) + 16); long len = until - from; if (len <= 0) continue; long skip = r.Next(3) == 0 ? r.Next((int)Math.Min(len, 100000)) : 0; from += skip; len -= skip; len = Math.Max(1, Math.Min(len, 1 + r.Next(r.Next(4) == 0 ? 4096 : 300)));
          long at = r.Next((int)total), run = 0, start = -1; for (long i = 0; i < total; i++) { long b = (at + i) % total; if (b == 0) run = 0; if ((map[16 + b / 8] >> (int)(b & 7) & 1) == 0) { run++; if (run == len) { start = b - len + 1; break; } } else run = 0; } if (start < 0) continue;
          var m = new byte[32]; BitConverter.GetBytes(h.DangerousGetHandle().ToInt64()).CopyTo(m, 0); BitConverter.GetBytes(from).CopyTo(m, 8); BitConverter.GetBytes(start).CopyTo(m, 16); BitConverter.GetBytes((int)len).CopyTo(m, 24); var t0 = DateTime.Now;
          bool ok = DeviceIoControl(v, 0x90074, m, 32, null, 0, out got, IntPtr.Zero); int e = ok ? 0 : Marshal.GetLastWin32Error(); var ms = (DateTime.Now - t0).TotalMilliseconds;
          lock (errs) { tried++; if (ok) { moved++; blocks += len; for (long b = start; b < start + len; b++) map[16 + b / 8] |= (byte)(1 << (int)(b & 7)); } else { int c; errs.TryGetValue(e, out c); errs[e] = c + 1; } if (ms > worst) worst = ms; } } } } } catch (Exception e) { fatal = e.Message; } }); th.IsBackground = true; th.Start(); ts.Add(th); }
    int stuck = 0; foreach (var th in ts) if (!th.Join(Math.Max(1, (int)(end.AddSeconds(60) - DateTime.Now).TotalMilliseconds))) stuck++; string es = ""; foreach (var x in errs) es += " " + x.Key + "x" + x.Value;
    return "requests=" + tried + " moved=" + moved + " blocks=" + blocks + " longest=" + (int)worst + "ms stuck threads=" + stuck + " errors:" + es + " denied=" + denied + " " + fatal; }
  // changes a file in the cache and on the disk, and compares it all the time with a copy in memory
  static string Churn(string f, int sec, int seed) { var hist = new List<long[]>(); var r = new Random(seed); int wt = 0; long ops = 0, bad = 0; string where = ""; var end = DateTime.Now.AddSeconds(sec); byte[] m = File.ReadAllBytes(f); int size = m.Length; Array.Resize(ref m, size * 2);
    var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1); string cur = ""; try { while (DateTime.Now < end) { int o = r.Next(size), n = Math.Min(size - o, 1 + r.Next(r.Next(5) == 0 ? 300000 : 9000)); ops++; int kind = r.Next(12); cur = " op " + ops + " kind " + kind + " at " + o + "+" + n + " size " + size + " length " + s.Length;
      switch (kind) { case 0: s.Flush(true); hist.Add(new long[] { ops, 0, 0, size }); break;
        case 1: s.Dispose(); s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1, (wt = r.Next(2)) == 0 ? FileOptions.None : FileOptions.WriteThrough); hist.Add(new long[] { ops, 1, wt, size }); break;
        case 2: { int z = m.Length / 2 + r.Next(-60000, 60000); s.SetLength(z); if (z > size) Array.Clear(m, size, z - size); hist.Add(new long[] { ops, 2, size, z }); size = z; break; }
        case 3: case 4: case 5: case 6: { var b = new byte[n]; r.NextBytes(b); s.Position = o; s.Write(b, 0, n); Buffer.BlockCopy(b, 0, m, o, n); hist.Add(new long[] { ops, 3, o, o + n }); break; }
        default: { var b = new byte[n]; s.Position = o; int g = 0, x; while (g < n && (x = s.Read(b, g, n - g)) > 0) g += x; for (int i = 0; i < n; i++) if (i >= g || b[i] != m[o + i]) { if (bad++ == 0) { int p = o + i, w = 0; for (int q1 = i; q1 < n; q1++) if (q1 >= g || b[q1] != m[o + q1]) w++; where = " first at " + p + " of " + size + " op " + ops + " read " + o + "+" + n + " got " + g + " bad bytes " + w + " data " + BitConverter.ToString(b, i, Math.Min(8, n - i)) + " expected " + BitConverter.ToString(m, p, 8) + " history"; for (int k = hist.Count - 1, c = 0; k >= 0 && c < 14; k--) { var e = hist[k]; if (e[1] < 3 || (e[2] <= p && e[3] > p)) { c++; where += " " + e[0] + ":" + "FOSW"[(int)e[1]] + e[2] + "-" + e[3]; } } } break; } break; } } } } catch (Exception e) { string again; try { s.Flush(true); again = "ok"; } catch (Exception e2) { again = e2.Message; } string st = e.StackTrace; return "FAILED " + e.Message + " 0x" + e.HResult.ToString("X") + cur + " length now " + s.Length + " wrong=" + bad + " flush again: " + again + " in " + st.Replace("\r", "").Replace("\n", "|"); } finally { s.Dispose(); }
    byte[] q = File.ReadAllBytes(f); Array.Resize(ref m, size); if (!Same(q, m)) { bad++; where += " end"; } using (var h = System.Security.Cryptography.SHA256.Create()) return "operations=" + ops + " wrong=" + bad + where + " sha=" + BitConverter.ToString(h.ComputeHash(m)).Replace("-", "").ToLower(); }
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(SafeFileHandle h, int c, ref long i, int l);
  static void Resize(FileStream s, long z) { s.Flush(); if (!SetFileInformationByHandle(s.SafeFileHandle, 6, ref z, 8)) throw new Exception("resize error " + Marshal.GetLastWin32Error()); }
  static FileStream Opened(string f, int opt) { var h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 3, opt < 4 ? 0 : (uint)opt, IntPtr.Zero); if (h.IsInvalid) throw new Exception("open error " + Marshal.GetLastWin32Error()); return new FileStream(h, FileAccess.ReadWrite, 4096); }
  // a file is truncated, then extended without being written: zeros must follow the old end
  static string Tail(string dir) { string res = ""; int bad = 0, no = 0; foreach (int opt in new[] { 0, 0x20000000, 1, 2, 3 }) foreach (int cut in new[] { 5000, 70001, 4096 }) foreach (int grow in new[] { 5900, 71000, 200000 }) foreach (bool two in new[] { false, true }) {
      if (grow <= cut) continue; string f = dir + "\\tail" + no++ + ".bin"; var d = new byte[100000]; for (int i = 0; i < d.Length; i++) d[i] = 0xAA; File.WriteAllBytes(f, d);
      try { FileStream s = Opened(f, opt); if (opt == 1) { s.Position = 100000; s.Write(d, 0, 30000); s.Flush(); } Resize(s, cut); if (two) { s.Dispose(); s = Opened(f, opt); } Resize(s, grow); if (opt == 2) using (var mm = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateFromFile(s, null, 0, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.ReadWrite, null, HandleInheritability.None, true)) using (var v = mm.CreateViewAccessor()) { v.Write(grow - 10, (byte)0x55); v.Flush(); } int end = grow; if (opt == 3) { end = Math.Max(cut, grow - 5000); Resize(s, end); } s.Dispose();
        var q = File.ReadAllBytes(f); int w = q.Length == end ? 0 : 1; for (int i = 0; i < q.Length; i++) if (q[i] != (opt == 2 && i == grow - 10 ? 0x55 : i < cut ? 0xAA : 0)) w++; if (w > 0) { bad++; res += " [opt " + opt.ToString("X") + " cut " + cut + " grow " + grow + " two " + two + " bad " + w + "]"; }
      } catch (Exception e) { bad++; res += " [opt " + opt.ToString("X") + " cut " + cut + " grow " + grow + " " + e.Message + "]"; } }
    return "files=" + no + " bad=" + bad + res; }
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFilePointerEx(SafeFileHandle h, long at, out long pos, int how);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int done, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int done, IntPtr ov);
  // reads a file without the cache
  static string Disk(string f, byte[] want) { int room = (want.Length + 8191) & ~4095, done, w = 0, at = -1; var x = CreateFileW(f, 0x80000000, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); if (x.IsInvalid) return "open error " + Marshal.GetLastWin32Error();
    IntPtr q0 = Marshal.AllocHGlobal(room + 4096), q1 = new IntPtr((q0.ToInt64() + 4095) & ~4095L); try { if (!ReadFile(x, q1, room, out done, IntPtr.Zero) && want.Length > 0) return "read error " + Marshal.GetLastWin32Error(); if (done != want.Length) return "length " + done + " instead of " + want.Length; var b = new byte[done]; Marshal.Copy(q1, b, 0, done);
      for (int i = 0; i < done; i++) if (b[i] != want[i] && w++ == 0) at = i; return w == 0 ? "" : w + " wrong bytes from " + at; } finally { Marshal.FreeHGlobal(q0); x.Dispose(); } }
  // the free place with the most blocks
  static bool Largest(SafeFileHandle v, out long at, out long len) { at = len = 0; var o = new byte[2 << 20]; int n; if (!DeviceIoControl(v, 0x9006F, new byte[8], 8, o, o.Length, out n, IntPtr.Zero)) return false;
    long total = BitConverter.ToInt64(o, 8), run = 0; for (long b = 0; b < total; b++) { if ((o[16 + b / 8] >> (int)(b & 7) & 1) != 0) { run = 0; continue; } if (++run > len) { len = run; at = b - run + 1; } } return len > 0; }
  // a file is deleted, truncated, renamed or replaced while it is moved: this must not look like a damaged volume
  static string Vanish(string l, int sec, int seed) { Privilege(); var r = new Random(seed); var end = DateTime.Now.AddSeconds(sec); var errs = new SortedDictionary<string, int>(); int files = 0, bad = 0, stuck = 0; string where = "";
    string[] kinds = { "deleted, handle closed during a move", "deleted, handle still open", "truncated", "renamed", "replaced", "deleted between two moves", "shortened, then as long as before", "shortened, then written again", "written in the cache", "written without the cache" }; string kept = "";
    using (var v = Vol(l)) while (DateTime.Now < end) { int kind = files++ % kinds.Length; string f = l + ":\\other\\gone.bin", g = l + ":\\other\\gone2.bin"; byte[] want = null;
      Action<string> count = x => { lock (errs) { int c; errs.TryGetValue(kinds[kind] + ": " + x, out c); errs[kinds[kind] + ": " + x] = c + 1; } };
      try { bool keep = kind > 1 && kind != 5 && files <= kinds.Length; int size = keep ? r.Next(900000, 1500000) : r.Next(2000000, 9000000); if (kind == 9) size &= ~4095; File.WriteAllBytes(f, Data(files, size)); if (files / kinds.Length % 2 == 0) using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite)) s.Flush(true); var h = CreateFileW(f, 0x100080, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero); if (h.IsInvalid) { count("open error " + Marshal.GetLastWin32Error()); continue; }
        long raw = h.DangerousGetHandle().ToInt64(); var first = new ManualResetEvent(false);
        var th = new Thread(() => { try { for (int i = 0; i < 6; i++) { var p = new byte[65536]; int got; long at, len; if (!DeviceIoControl(h, 0x90073, new byte[8], 8, p, p.Length, out got, IntPtr.Zero) && Marshal.GetLastWin32Error() != 234) { count("query error " + Marshal.GetLastWin32Error()); first.Set(); return; }
            int cnt = Math.Min(BitConverter.ToInt32(p, 0), (p.Length - 16) / 16); if (cnt == 0 || !Largest(v, out at, out len)) { count("nothing to move"); first.Set(); return; } len = Math.Min(len, BitConverter.ToInt64(p, 16 * cnt));
            var m = new byte[32]; BitConverter.GetBytes(raw).CopyTo(m, 0); BitConverter.GetBytes(at).CopyTo(m, 16); BitConverter.GetBytes((int)len).CopyTo(m, 24); if (kind != 5 || i > 0) first.Set();
            // every second time in four parts, without looking at the file again: the driver must not trust what it was before
            int parts = i % 2 == 0 && len > 8 ? 4 : 1; long part = len / parts; for (int k = 0; k < parts; k++) { BitConverter.GetBytes(part * k).CopyTo(m, 8); BitConverter.GetBytes(at + part * k).CopyTo(m, 16); BitConverter.GetBytes((int)part).CopyTo(m, 24);
              bool ok = DeviceIoControl(v, 0x90074, m, 32, null, 0, out got, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); count(ok ? "moved" : "error " + e); first.Set(); } } } catch (ObjectDisposedException) { } catch (Exception e) { count(e.GetType().Name); } finally { first.Set(); } }); th.IsBackground = true; th.Start();
        first.WaitOne(30000); if (kind != 5) Thread.Sleep(r.Next(40));
        if (kind == 0) { File.Delete(f); h.Dispose(); } if (kind == 1 || kind == 5) File.Delete(f);
        if (kind == 2) { int z = r.Next(3) == 0 ? 0 : r.Next(size); using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete)) s.SetLength(z); want = Data(files, size); Array.Resize(ref want, z); }
        if (kind == 3) { File.Move(f, g); want = Data(files, size); } if (kind == 4) { want = Data(files + 1000, r.Next(1, 3000000)); using (var s = new FileStream(f, FileMode.Create, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete)) s.Write(want, 0, want.Length); }
        if (kind >= 6) { want = Data(files, size); for (int i = 0; i < 5; i++) { Thread.Sleep(r.Next(15)); int z = r.Next(size), n = Math.Min(size - z, 1 + r.Next(400000)); var b = new byte[size]; r.NextBytes(b);
            if (kind == 9) { z &= ~4095; n = (Math.Min(size - z, n) + 4095) & ~4095; var x = CreateFileW(f, 0xC0000000, 7, IntPtr.Zero, 3, 0xA0000000, IntPtr.Zero); if (x.IsInvalid) throw new Exception("open error " + Marshal.GetLastWin32Error()); IntPtr q0 = Marshal.AllocHGlobal(n + 4096), q1 = new IntPtr((q0.ToInt64() + 4095) & ~4095L); Marshal.Copy(b, z, q1, n);
              long pos; int done; bool ok = SetFilePointerEx(x, z, out pos, 0) && WriteFile(x, q1, n, out done, IntPtr.Zero) && done == n; int e = Marshal.GetLastWin32Error(); Marshal.FreeHGlobal(q0); x.Dispose(); if (!ok) throw new Exception("write error " + e); Buffer.BlockCopy(b, z, want, z, n); continue; }
            using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete)) {
              if (kind == 8) { s.Position = z; s.Write(b, z, n); Buffer.BlockCopy(b, z, want, z, n); if (i % 2 == 0) s.Flush(true); continue; }
              s.SetLength(z); if (kind == 6) { s.SetLength(size); Array.Clear(want, z, size - z); } else { s.Position = z; s.Write(b, z, size - z); Buffer.BlockCopy(b, z, want, z, size - z); } } } }
        if (!th.Join(60000)) { stuck++; count("STUCK"); return "stuck after " + kinds[kind]; } h.Dispose(); string q = kind == 3 ? g : f;
        if (want == null) { int w = 0; while (File.Exists(q) && w < 50) { Thread.Sleep(100); w++; } if (w > 0) count(w < 50 ? "name freed late, another program had it open" : "NAME NOT FREED"); } if (want == null ? File.Exists(q) : !Same(File.ReadAllBytes(q), want)) { bad++; where += " " + kinds[kind] + " file " + files; }
        // what is on the disk, not in the cache
        if (want != null) { using (var s = new FileStream(q, FileMode.Open, FileAccess.ReadWrite)) s.Flush(true); string why = Disk(q, want); if (why != "") { bad++; where += " " + kinds[kind] + " file " + files + " on the disk: " + why; } }
        if (keep) { string to = l + ":\\other\\kept" + kind + ".bin"; File.Move(q, to); using (var h2 = System.Security.Cryptography.SHA256.Create()) kept += " kept" + kind + "=" + BitConverter.ToString(h2.ComputeHash(want)).Replace("-", "").ToLower(); } else if (want != null) File.Delete(q);
      } catch (Exception e) { count("EXCEPTION " + e.Message); } }
    string t = ""; foreach (var x in errs) t += "; " + x.Key + " x" + x.Value; return "files=" + files + " wrong=" + bad + where + " stuck=" + stuck + t + " |" + kept; }
  // files are made shorter, then longer, while the lazy writer writes them: the new part must be zero, the rest must not change
  static string Grow(string l, int sec) { Directory.CreateDirectory(l + ":\\other"); var end = DateTime.Now.AddSeconds(sec); int rounds = 0, old = 0, lost = 0, errors = 0; string where = ""; var all = new List<Thread>();
    for (int t = 0; t < 12; t++) { int id = t; var th = new Thread(() => { string f = l + ":\\other\\grow" + id + ".bin"; var r = new Random(100 + id); try { while (DateTime.Now < end) { int size = r.Next(300000, 1500000); var b = Data(id, size); for (int i = 0; i < size; i++) b[i] |= 1;
        using (var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 1)) { s.Write(b, 0, size);
          for (int k = 0; k < 40 && DateTime.Now < end; k++) { int z = r.Next(3) == 0 ? r.Next(1, 40000) : r.Next(1, size); s.SetLength(z); s.SetLength(size); if (r.Next(2) == 0) Thread.Sleep(r.Next(4)); var c = new byte[size]; s.Position = 0; int n = 0, m; while (n < size && (m = s.Read(c, n, size - n)) > 0) n += m;
            int o = 0, at = -1, w = 0; for (int i = 0; i < size; i++) if (i < z ? c[i] != b[i] : c[i] != 0) { if (i < z) w++; else o++; if (at < 0) at = i; }
            lock (all) { rounds++; if (o > 0) old++; if (w > 0) lost++; if (at >= 0 && where.Length < 900) where += " [file " + id + " round " + k + " cut at " + z + " of " + size + ": " + o + " old bytes, " + w + " lost, first at " + at + "]"; }
            s.Position = 0; s.Write(b, 0, size); if (r.Next(8) == 0) Thread.Sleep(r.Next(1200)); } } } } catch (Exception e) { lock (all) { errors++; where += " [" + e.Message + "]"; } } }); th.IsBackground = true; all.Add(th); }
    foreach (var x in all) x.Start(); int stuck = 0; foreach (var x in all) if (!x.Join((sec + 120) * 1000)) stuck++; return "rounds=" + rounds + " old data=" + old + " lost data=" + lost + " errors=" + errors + " stuck=" + stuck + where; }
  // one value for each KB of a file, 0000 if it has only zeros
  static string Kb(string f) { var q = File.ReadAllBytes(f); var t = new StringBuilder(); t.Append(q.Length).Append(':'); for (int i = 0; i < q.Length; i += 1024) { uint h = 1; bool z = true; for (int k = i; k < i + 1024 && k < q.Length; k++) { h = (h * 31 + q[k]) % 65521; if (q[k] != 0) z = false; } t.Append((z ? 0 : h == 0 ? 1 : h).ToString("x4")); } return t.ToString(); }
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
      case "tail": return Tail(a[1]);
      case "hashes": return Hashes(a[1]);
      case "shuffle": return Shuffle(a[1], a[2], int.Parse(a[3]), int.Parse(a[4]), a[5] == "1");
      case "churn": return Churn(a[1], int.Parse(a[2]), int.Parse(a[3]));
      case "vanish": return Vanish(a[1], int.Parse(a[2]), int.Parse(a[3]));
      case "grow": return Grow(a[1], int.Parse(a[2]));
      case "kb": return Kb(a[1]);
      case "small": return Small(a[1], int.Parse(a[2]));
      case "hotplug": return Hotplug(a[1]);
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
