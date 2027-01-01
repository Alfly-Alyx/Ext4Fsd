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
  static string Write(string f, int seed, int n, string mode) { var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite); try { s.Write(Data(seed, n), 0, n); } catch (Exception) { try { s.Close(); } catch (Exception) { } throw; }
    if (mode == "keep") { try { s.Flush(true); } catch (Exception) { try { s.Close(); } catch (Exception) { } throw; } lock (open) open[f] = s; } else s.Close(); return "ok"; }
  static string Why(byte[] x, int g, int n) { var y = Data(g, n); int first = 0, zero = 0; while (first < x.Length && first < n && x[first] == y[first]) first++; for (int i = first; i < x.Length; i++) if (x[i] == 0) zero++;
    string old = "no"; for (int k = 12; k <= 120 && old == "no"; k += 12) if (g >= k && x.Length > 0 && Same(x, Data(g - k, x.Length))) old = k + " rounds before"; return "length=" + x.Length + "/" + n + " first difference=" + first + " zeros after=" + zero + " older file=" + old; }
  static string Load(string d, int sec, int nt, bool flushVol) {
    long ops = 0, bad = 0; double worst = 0; bool told = false; var since = new DateTime[nt]; for (int t = 0; t < nt; t++) since[t] = DateTime.Now.AddSeconds(3); var err = new List<string>(); var end = DateTime.Now.AddSeconds(sec); var ts = new List<Thread>();
    for (int t = 0; t < nt; t++) { int id = t; var th = new Thread(() => { var r = new Random(id); string rep = d + "\\t" + id; int i = 0, row = 0; try { Directory.CreateDirectory(rep); } catch (Exception e) { lock (err) err.Add(e.Message); }
        while (DateTime.Now < end && row < 20) { var t0 = DateTime.Now; since[id] = t0; try { string f = rep + "\\f" + (i % 12) + ".bin"; int g = id * 100000 + i, n = r.Next(1, 120000);
            using (var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite)) { var b = Data(g, n); s.Write(b, 0, n / 2); if (i % 3 == 0) s.Flush(true); s.Write(b, n / 2, n - n / 2); if (i % 5 == 0) s.Flush(true); }
            var got = File.ReadAllBytes(f); if (!Same(got, Data(g, n))) { Interlocked.Increment(ref bad); Say("WRONG thread " + id + " i=" + i + " " + Why(got, g, n) + " flushed=" + (i % 5 == 0 ? "all" : i % 3 == 0 ? "half" : "no")); }
            if (i % 4 == 1) File.Delete(f); if (i % 7 == 2) { string z = rep + "\\r.bin"; if (File.Exists(z)) File.Delete(z); if (File.Exists(f)) File.Move(f, z); }
            if (flushVol && id == 0 && i % 6 == 0) Flush(d.Substring(0, 1)); Interlocked.Increment(ref ops); row = 0; } catch (Exception e) { row++; var st = e.StackTrace.Split('\n'); string wh = ""; foreach (var q in st) if (q.Contains("System.IO.File")) wh = q.Trim().Split('(')[0]; lock (err) err.Add(e.Message + " [" + id + ", i=" + i + ", " + wh + ", " + DateTime.Now.ToString("HH:mm:ss.fff") + "]"); if (e.Message.Contains("already exists")) { string z = rep + "\\r.bin", w = ""; try { bool x = File.Exists(z); bool y = Array.IndexOf(Directory.GetFiles(rep), z) >= 0; w = "exists=" + x + " listed=" + y; using (var h = new FileStream(z, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) w += " open ok, length=" + h.Length; } catch (Exception e2) { w += " open: " + e2.Message; } Say("COLLISION thread " + id + " i=" + i + " " + w); } }
          i++; var ms = (DateTime.Now - t0).TotalMilliseconds; lock (err) if (ms > worst) worst = ms; } }); th.IsBackground = true; th.Start(); ts.Add(th); }
    while (DateTime.Now < end) { Thread.Sleep(100); for (int t = 0; t < nt; t++) if ((DateTime.Now - since[t]).TotalMilliseconds > 3000 && !told) { told = true; Say("STALL thread " + t + " rounds=" + ops); } }
    int stuck = 0; foreach (var th in ts) if (!th.Join(Math.Max(1, (int)(end.AddSeconds(60) - DateTime.Now).TotalMilliseconds))) stuck++;
    lock (err) return "rounds=" + ops + " wrong=" + bad + " stuck threads=" + stuck + " longest=" + (int)worst + "ms errors=" + err.Count + (err.Count > 0 ? " first: " + string.Join(" / ", err.GetRange(0, Math.Min(3, err.Count)).ToArray()) : ""); }
  // reads and writes blocks of 64 KiB without the cache, on one handle; every request that fails is counted with its error
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFilePointerEx(SafeFileHandle h, long p, IntPtr np, uint m);
  [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(SafeFileHandle h, int c, ref long b, int n);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  static string NoCache(string f, int sec) { const int B = 65536; int reads = 0, writes = 0, wrong = 0, reopen = 0; double worst = 0; var err = new SortedDictionary<string, int>(); var seed = new int[64]; var mem = VirtualAlloc(IntPtr.Zero, (IntPtr)B, 0x3000, 4); var got = new byte[B];
    Action<string> fail = w => { string k = w + " error " + Marshal.GetLastWin32Error(); err[k] = err.ContainsKey(k) ? err[k] + 1 : 1; }; SafeFileHandle h = null; var end = DateTime.Now.AddSeconds(sec); int r, i = 0;
    while (DateTime.Now < end) { var t0 = DateTime.Now;
      if (h == null) { h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 4, 0x20000080, IntPtr.Zero); if (h.IsInvalid) { fail("open"); h = null; Thread.Sleep(200); continue; } reopen++; }
      int b = i % 64, q = (i * 7) % 64; i++; bool ok = true;
      Marshal.Copy(Data(i, B), 0, mem, B); seed[b] = 0; SetFilePointerEx(h, (long)b * B, IntPtr.Zero, 0);
      if (WriteFile(h, mem, B, out r, IntPtr.Zero) && r == B) { writes++; seed[b] = i; } else { fail("write"); ok = false; }
      if (seed[q] != 0) { SetFilePointerEx(h, (long)q * B, IntPtr.Zero, 0); if (ReadFile(h, mem, B, out r, IntPtr.Zero) && r == B) { reads++; Marshal.Copy(mem, got, 0, B); if (!Same(got, Data(seed[q], B))) wrong++; } else { fail("read"); ok = false; } }
      if (!ok) { h.Close(); h = null; Thread.Sleep(100); } var ms = (DateTime.Now - t0).TotalMilliseconds; if (ms > worst) worst = ms; }
    if (h != null) h.Close(); string o = ""; foreach (var e in err) o += ", " + e.Key + " x" + e.Value; return "reads=" + reads + " writes=" + writes + " wrong=" + wrong + " opened=" + reopen + " longest=" + (int)worst + "ms errors:" + (o == "" ? " none" : o.Substring(1)); }
  [DllImport("ntdll")] static extern uint NtSetEaFile(SafeFileHandle h, out Iosb s, byte[] b, int n); [StructLayout(LayoutKind.Sequential)] struct Iosb { public IntPtr Status, Information; }
  static string SetEa(string f, string name, string v) { var b = new byte[8 + name.Length + 1 + v.Length]; b[5] = (byte)name.Length; b[6] = (byte)v.Length; Encoding.ASCII.GetBytes(name).CopyTo(b, 8); Encoding.ASCII.GetBytes(v).CopyTo(b, 9 + name.Length); Iosb s;
    using (var h = CreateFileW(f, 0x120116, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error(); uint r = NtSetEaFile(h, out s, b, b.Length); return r == 0 ? "ok" : "status " + r.ToString("x"); } }
  // writes a new file without the cache, 16 KiB at a time, so that each write makes it longer
  static string Append(string f, int seed, int n) { const int B = 16384; var d = Data(seed, n * B); var mem = VirtualAlloc(IntPtr.Zero, (IntPtr)B, 0x3000, 4); int r;
    using (var h = CreateFileW(f, 0xC0000000, 3, IntPtr.Zero, 2, 0x20000080, IntPtr.Zero)) { if (h.IsInvalid) return "open error " + Marshal.GetLastWin32Error();
      for (int i = 0; i < n; i++) { Marshal.Copy(d, i * B, mem, B); if (!WriteFile(h, mem, B, out r, IntPtr.Zero) || r != B) return "write " + i + " error " + Marshal.GetLastWin32Error(); Thread.Sleep(8); } } return "ok"; }
  // the file exists and is on the disk: it is made shorter, then longer (size: without a write, write: with new data in the cache), or its data is replaced (new)
  static string Shorter(string f, int seed, int cut, int to, string mode) { var b = Data(seed, to); for (int i = 0; i < to; i++) b[i] |= 1;
    using (var s = new FileStream(f, mode == "new" ? FileMode.Create : FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1)) { if (mode != "new") s.SetLength(cut); if (mode == "size") s.SetLength(to); else { s.Position = cut; s.Write(b, cut, to - cut); } Thread.Sleep(300); } return "ok"; }
  static string Small(string d, int n) { Directory.CreateDirectory(d); var b = Data(7, 2000); var t = DateTime.Now; string e1 = "", e2 = ""; int bad = 0, lost = 0;
    for (int i = 0; i < n; i++) try { File.WriteAllBytes(d + "\\p" + i, b); } catch (Exception e) { if (bad++ == 0) e1 = " first: " + e.Message; } int ms = (int)(DateTime.Now - t).TotalMilliseconds;
    for (int i = 0; i < n; i++) try { if (!Same(File.ReadAllBytes(d + "\\p" + i), b)) throw new Exception("wrong data p" + i); } catch (Exception e) { if (lost++ == 0) e2 = " first: " + e.Message; }
    return n + " files in " + ms + " ms, failed=" + bad + e1 + ", not read back=" + lost + e2 + ", listed=" + Directory.GetFiles(d).Length; }
  // renames over a name that was just deleted while another thread looks at this name; counts the names that can't be deleted any more
  static string Race(string d, int sec) {
    int moves = 0, refused = 0, stuck = 0, n = 0; string first = ""; var end = DateTime.Now.AddSeconds(sec); Directory.CreateDirectory(d); string z = d + "\\z0"; bool stop = false, idle = false; var b = Data(5, 3000);
    var th = new Thread(() => { while (!stop) { if (idle) { Thread.Sleep(1); continue; } string x = z; try { File.Exists(x); using (var h = new FileStream(x, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) h.ReadByte(); } catch (Exception) { } } }); th.IsBackground = true; th.Start();
    for (int i = 0; DateTime.Now < end; i++) { string f = d + "\\f" + (i % 7);
      try { File.WriteAllBytes(f, b); File.Delete(z); File.Move(f, z); moves++; }
      catch (Exception e) { refused++; if (first == "") first = e.Message; idle = true; Thread.Sleep(20);
        try { File.Delete(z); } catch (Exception) { } Thread.Sleep(20);
        if (File.Exists(z) && Array.IndexOf(Directory.GetFiles(d), z) < 0) { stuck++; z = d + "\\z" + (++n); }
        idle = false; } }
    stop = true; th.Join(2000); return "renames=" + moves + " refused=" + refused + " names stuck=" + stuck + (first == "" ? "" : " first: " + first); }
  static string Ps(string b64) { var p = new Process(); p.StartInfo = new ProcessStartInfo("powershell.exe", "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + b64) { UseShellExecute = false, RedirectStandardOutput = true }; p.Start(); string o = p.StandardOutput.ReadToEnd(); p.WaitForExit(); return o.Trim(); }
  static string Hotplug(string n) { using (var h = CreateFileW(@"\\.\PhysicalDrive" + n, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero)) { var b = new byte[8]; int r; return DeviceIoControl(h, 0x2D0C14, null, 0, b, 8, out r, IntPtr.Zero) ? "MediaRemovable=" + b[4] + " MediaHotplug=" + b[5] + " DeviceHotplug=" + b[6] : "error " + Marshal.GetLastWin32Error(); } }
  // files are made shorter, then longer, many at the same time: zeros must follow the old end, at once, after the close, and on the disk (the sums are in "manifest")
  // a small sum for each 512 bytes, to see later which ones are wrong: same formula as in run.py
  public static string Parts(byte[] b) { var t = new StringBuilder(); for (int i = 0; i < b.Length; i += 512) { int z = 0; for (int j = i; j < i + 512 && j < b.Length; j++) z = (z * 31 + b[j] + 1) & 0xffff; t.Append(z.ToString("x4")); } return t.ToString(); }
  static string Tails(string dir, int sec, int nt, int seed) { Directory.CreateDirectory(dir); long cycles = 0, bad = 0, errors = 0; var said = new List<string>(); var man = new List<string>(); var end = DateTime.Now.AddSeconds(sec); var ts = new List<Thread>();
    for (int t = 0; t < nt; t++) { int id = t; var th = new Thread(() => { const int F = 30; var r = new Random(seed * 100 + id); var m = new byte[F][]; var s = new FileStream[F]; int k = 0; string c = "";
      Func<int, string> name = x => dir + "\\" + id + "_" + x; Action<int> close = x => { var o = s[x]; s[x] = null; if (o != null) o.Close(); };
      Action<int> reopen = x => { close(x); s[x] = new FileStream(name(x), FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1); };
      while (DateTime.Now < end) { k = r.Next(F); c = ""; try {
          if (m[k] == null) { s[k] = new FileStream(name(k), FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 1); m[k] = new byte[0]; c += "new "; } else if (s[k] == null) { reopen(k); c += "open "; }
          int n = 4096 + r.Next(30000); var b = Data(r.Next(256), n); for (int i = 0; i < n; i++) b[i] |= 1; s[k].Position = 0; s[k].Write(b, 0, n); var w = m[k]; if (w.Length < n) Array.Resize(ref w, n); Buffer.BlockCopy(b, 0, w, 0, n);
          if (r.Next(4) == 0) { s[k].Flush(true); c += "flush "; } if (r.Next(4) == 0) { reopen(k); c += "reopen "; }
          FileStream o2 = null; Thread t2 = null; if (r.Next(3) == 0) { o2 = new FileStream(name(k), FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 1); o2.ReadByte(); int late = r.Next(3); t2 = new Thread(() => { Thread.SpinWait(late * 2000); o2.Close(); }); t2.Start(); c += "other closes "; }
          int cut = 1 + r.Next(w.Length - 1); try { s[k].SetLength(cut); } finally { if (t2 != null) t2.Join(); } Array.Resize(ref w, cut); c += "cut " + cut + " ";
          if (r.Next(4) == 0) { Thread.Sleep(r.Next(20)); c += "wait "; } if (r.Next(6) == 0) { reopen(k); c += "reopen "; }
          int to = cut + 3 + r.Next(r.Next(2) == 0 ? 4096 : 20000); Array.Resize(ref w, to); if (r.Next(3) > 0) { s[k].SetLength(to); c += "length " + to + " "; } else { s[k].Position = to - 3; s[k].Write(b, 0, 3); Buffer.BlockCopy(b, 0, w, to - 3, 3); c += "write until " + to + " "; }
          m[k] = w; byte[] q = null; string phase = "open";
          if (r.Next(2) == 0) { q = new byte[to]; s[k].Position = 0; int g = 0, x; while (g < to && (x = s[k].Read(q, g, to - g)) > 0) g += x; }
          if ((q == null || Same(q, w)) && r.Next(2) == 0) { close(k); q = File.ReadAllBytes(name(k)); phase = "closed"; }
          Interlocked.Increment(ref cycles);
          if (q != null && !Same(q, w)) { Interlocked.Increment(ref bad); int a = 0, z = 0, last = 0; for (int i = 0; i < to; i++) if (i >= q.Length || q[i] != w[i]) { if (z++ == 0) a = i; last = i; } lock (said) said.Add(phase + ": " + name(k) + " " + c + "got " + q.Length + ", " + z + " bytes wrong from " + a + " to " + last); close(k); m[k] = null; }
        } catch (Exception e) { Interlocked.Increment(ref errors); lock (said) said.Add(name(k) + " " + c + e.Message); try { close(k); } catch (Exception) { } m[k] = null; } }
      for (k = 0; k < F; k++) if (m[k] != null) { try { close(k); } catch (Exception e) { lock (said) said.Add("close " + e.Message); } using (var h = System.Security.Cryptography.SHA256.Create()) lock (man) man.Add(id + "_" + k + " " + BitConverter.ToString(h.ComputeHash(m[k])).Replace("-", "").ToLower() + " " + Parts(m[k])); } }); th.IsBackground = true; th.Start(); ts.Add(th); }
    int stuck = 0; foreach (var th in ts) if (!th.Join(Math.Max(1, (int)(end.AddSeconds(60) - DateTime.Now).TotalMilliseconds))) stuck++; lock (man) File.WriteAllLines(dir + "\\manifest", man.ToArray());
    foreach (var x in said) Say("TAIL " + x); return "cycles=" + cycles + " wrong=" + bad + " errors=" + errors + " stuck threads=" + stuck + (said.Count > 0 ? " first: " + said[0] : ""); }
  // files made longer by CreateFileMapping: the driver gets the new size while Windows creates the section
  static string Later(string f, int n, byte[] w) { int z = (n + 4095) & ~4095, x; var o = new byte[n]; IntPtr m = Marshal.AllocHGlobal(z + 4096), al = new IntPtr((m.ToInt64() + 4095) & ~4095L), ov = Marshal.AllocHGlobal(32); // not a FileStream: it asks only for the bytes until the end of the file, which the system refuses without the cache
    using (var ev = new ManualResetEvent(false)) using (var h = CreateFileW(f, 0x80000000, 3, IntPtr.Zero, 3, 0x60000000, IntPtr.Zero)) { if (h.IsInvalid) throw new Exception("asynchronous open error " + Marshal.GetLastWin32Error()); for (int i = 0; i < 32; i += 8) Marshal.WriteInt64(ov, i, 0); Marshal.WriteIntPtr(ov, 24, ev.SafeWaitHandle.DangerousGetHandle());
      if (!ReadFile(h, al, z, out x, ov) && Marshal.GetLastWin32Error() != 997) throw new Exception("asynchronous read error " + Marshal.GetLastWin32Error()); if (!ev.WaitOne(30000)) return "no answer in 30 s"; long got = Marshal.ReadInt64(ov, 8); if (got != n) return got + " bytes instead of " + n + ", status " + Marshal.ReadInt64(ov, 0).ToString("x"); }
    Marshal.Copy(al, o, 0, n); Marshal.FreeHGlobal(m); Marshal.FreeHGlobal(ov); return Same(o, w) ? "" : "other data"; }
  static byte[] Direct(string f, int n) { var o = new byte[n]; IntPtr m = Marshal.AllocHGlobal(n + 12288), al = new IntPtr((m.ToInt64() + 4095) & ~4095L); int x; using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 1, (FileOptions)0x20000000)) if (!ReadFile(s.SafeFileHandle, al, (n + 4095) & ~4095, out x, IntPtr.Zero) || x != n) throw new Exception("direct read " + x + " error " + Marshal.GetLastWin32Error()); Marshal.Copy(al, o, 0, n); Marshal.FreeHGlobal(m); return o; }
  static string Maps(string dir, int rounds) { Directory.CreateDirectory(dir); int bad = 0, errors = 0, done = 0; string first = ""; var man = new List<string>(); var names = new[] { "empty", "written", "size only", "written without the cache", "written, same handle", "size only, same handle", "shortened", "shortened, same handle", "never in the cache, shortened, then longer before the mapping" };
    foreach (int k0 in new[] { 8, 0 }) for (int i = 0; i < rounds; i++) for (int k = k0; k < (k0 == 8 ? 9 : 8); k++) { if (k0 == 0 && i + k == 0) Say("MAP first part: files=" + done + " wrong=" + bad + " errors=" + errors + first); string f = dir + "\\" + k + "_" + i, what = names[k] + " " + i; if (i == 0) Say("MAP " + what); try {
          int n = k == 3 || k == 8 ? 4096 * (1 + i % 5) : 5001 + 777 * i, cut = n, cap = n + 1 + (i % 3 == 0 ? 100 : i % 3 == 1 ? 5000 : 300000); var b = Data(i, n); for (int j = 0; j < n; j++) b[j] |= 1; var w = new byte[cap];
          FileStream s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite, 1, k == 3 || k == 8 ? (FileOptions)0x20000000 | FileOptions.WriteThrough : FileOptions.None);
          if (k == 3 || k == 8) { IntPtr m = Marshal.AllocHGlobal(n + 4096), al = new IntPtr((m.ToInt64() + 4095) & ~4095L); Marshal.Copy(b, 0, al, n); int x; bool ok = WriteFile(s.SafeFileHandle, al, n, out x, IntPtr.Zero); int e = Marshal.GetLastWin32Error(); Marshal.FreeHGlobal(m); if (!ok) throw new Exception("write error " + e); }
          else if (k == 2 || k == 5) s.SetLength(n); else if (k != 0) s.Write(b, 0, n);
          if (k >= 6) { cut = n - 1 - i * 37 % 3000; if (k != 8) s.SetLength(cut); else { long z = cut; if (!SetFileInformationByHandle(s.SafeFileHandle, 6, ref z, 8)) throw new Exception("shorter: error " + Marshal.GetLastWin32Error()); } } if (k == 1 || k == 3 || k == 4 || k >= 6) Buffer.BlockCopy(b, 0, w, 0, cut);
          if (k != 4 && k != 5 && k != 7) { s.Close(); s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1); }
          if (k == 8) { cap = n + 20000; Array.Resize(ref w, cap); s.SetLength(cap); if (!Same(Direct(f, cap), w)) { bad++; first += " read before the mapping: " + what + " cut=" + cut; } string z = Later(f, cap, w); if (z != "") { bad++; first += " asynchronous read: " + z + " " + what + " cut=" + cut; } } using (var mm = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateFromFile(s, null, cap, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.ReadWrite, null, HandleInheritability.None, false)) using (var v = mm.CreateViewAccessor(0, cap)) { var q = new byte[cap]; if (k != 8) v.ReadArray(0, q, 0, cap); if (k != 8 && !Same(q, w)) { bad++; first += " mapped: " + what; } v.Write(cap - 1, (byte)7); w[cap - 1] = 7; }
          s.Close(); if (k == 8 && !Same(Direct(f, cap), w)) { bad++; first += " on the disk: " + what + " cut=" + cut; } if (!Same(File.ReadAllBytes(f), w)) { bad++; first += " read: " + what; } done++;
          using (var h = System.Security.Cryptography.SHA256.Create()) man.Add(k + "_" + i + " " + BitConverter.ToString(h.ComputeHash(w)).Replace("-", "").ToLower());
        } catch (Exception e) { errors++; first += " " + what + ": " + e.Message; } }
    File.WriteAllLines(dir + "\\manifest", man.ToArray()); return "files=" + done + " wrong=" + bad + " errors=" + errors + (first.Length > 600 ? first.Substring(0, 600) : first); }
  // files made longer by CreateFileMapping while other threads close, rename and write the same files
  static string MapClose(string dir, int sec) { Directory.CreateDirectory(dir); const int F = 4; long maps = 0, closes = 0, moves = 0, other = 0; string first = ""; var end = DateTime.Now.AddSeconds(sec); var ts = new List<Thread>(); var at = new string[10]; for (int i = 0; i < F; i++) File.WriteAllBytes(dir + "\\f" + i, Data(i, 5000));
    for (int t = 0; t < 10; t++) { int id = t; var th = new Thread(() => { var r = new Random(id); while (DateTime.Now < end) { string f = dir + "\\f" + r.Next(F); try {
          if (id < 4) { at[id] = "map"; using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete, 1)) { long n = s.Length + 1 + r.Next(r.Next(2) == 0 ? 3000 : 60000); if (n > 1500000) { at[id] = "shorter"; s.SetLength(5000); continue; } using (var m = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateFromFile(s, null, n, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.ReadWrite, null, HandleInheritability.None, true)) using (var v = m.CreateViewAccessor(0, n)) v.Write(n - 1, (byte)id); } Interlocked.Increment(ref maps); }
          else if (id < 8) { at[id] = "open"; using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete, 1)) { at[id] = "write"; s.Write(new byte[] { 1, 2, 3 }, 0, 3); if (r.Next(8) == 0) { at[id] = "flush"; s.Flush(true); } at[id] = "close"; } Interlocked.Increment(ref closes); }
          else if (id == 8) { at[id] = "rename"; File.Move(f, f + "r"); File.Move(f + "r", f); Interlocked.Increment(ref moves); }
          else { at[id] = "new"; File.WriteAllBytes(dir + "\\n" + r.Next(20), Data(1, 3000)); at[id] = "delete"; File.Delete(dir + "\\n" + r.Next(20)); }
        } catch (Exception e) { lock (ts) if (other++ == 0) first = at[id] + ": " + e.Message; } at[id] = ""; } }); th.IsBackground = true; th.Start(); lock (ts) ts.Add(th); }
    string stuck = ""; for (int i = 0; i < 10; i++) if (!ts[i].Join(Math.Max(1, (int)(end.AddSeconds(60) - DateTime.Now).TotalMilliseconds))) stuck += " " + i + ":" + at[i]; return "mappings=" + maps + " closes=" + closes + " renames=" + moves + " refused=" + other + " stuck threads:" + (stuck == "" ? " none" : stuck) + " first refused: " + first; }
  static string Do(string[] a) {
    switch (a[0]) {
      case "ping": return "ok";
      case "write": return Write(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4]);
      case "close": { FileStream s; lock (open) { s = open[a[1]]; open.Remove(a[1]); } s.Close(); return "ok"; }
      case "read": return Same(File.ReadAllBytes(a[1]), Data(int.Parse(a[2]), int.Parse(a[3]))) ? "same" : "DIFFERENT";
      case "read0": { var b = File.ReadAllBytes(a[1]); var w = Data(3, 100000); Array.Resize(ref w, int.Parse(a[2])); return b.Length + " " + (Same(b, w) ? "same" : "DIFFERENT"); }
      case "mkdir": Directory.CreateDirectory(a[1]); return "ok";
      case "exists": return Directory.Exists(a[1] + ":\\") ? "yes" : "no";
      case "format": return new DriveInfo(a[1]).DriveFormat;
      case "flush": return Flush(a[1]);
      case "dismount": using (var h = Vol(a[1])) { string o = Io(h, "lock", 0x90018); return o + ", " + Io(h, "dismount", 0x90020); }
      case "tails": return Tails(a[1], int.Parse(a[2]), int.Parse(a[3]), int.Parse(a[4]));
      case "mapclose": return MapClose(a[1], int.Parse(a[2]));
      case "length": { var w = new FileStream(a[1], FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite); w.Write(Data(3, 100000), 0, 100000); w.Flush(); w.SetLength(long.Parse(a[2])); FileStream x = null; if (a[3] == "read") x = new FileStream(a[1], FileMode.Open, FileAccess.Read, FileShare.ReadWrite); Thread.Sleep(8000); w.Close(); if (x != null) { x.ReadByte(); Thread.Sleep(6000); x.Close(); } return new FileInfo(a[1]).Length.ToString(); } // longer without a write, open during a commit
      case "maps": return Maps(a[1], int.Parse(a[2]));
      case "load": return Load(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "1");
      case "nocache": return NoCache(a[1], int.Parse(a[2]));
      case "delete": File.Delete(a[1]); return File.Exists(a[1]) ? "still there" : "ok";
      case "setea": return SetEa(a[1], a[2], a[3]);
      case "late": { var s = new FileStream(a[1], FileMode.Create, FileAccess.ReadWrite); lock (open) open[a[1]] = s; s.SetLength(long.Parse(a[3]) * 4096); int n = int.Parse(a[4]) * 4096; s.Write(Data(int.Parse(a[2]), n), 0, n); return "ok"; }
      case "patch": { var s = new FileStream(a[1], FileMode.Open, FileAccess.ReadWrite, FileShare.Read, 1); lock (open) open[a[1]] = s; s.Position = long.Parse(a[2]); int n = int.Parse(a[4]); s.Write(Data(int.Parse(a[3]), n), 0, n); return "ok"; }
      case "scatter": { var s = new FileStream(a[1], FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 1); lock (open) open[a[1]] = s; long z = long.Parse(a[2]) - 16384; int k = 0; for (long p = 0; p < z; p += 8192, k++) { s.Position = p + 1024 * (k % 5) + 100; s.Write(Data(int.Parse(a[3]) + k, 3000), 0, 3000); } return "ok"; }
      case "sync": { FileStream s; lock (open) { s = open[a[1]]; open.Remove(a[1]); } try { s.Flush(true); if (long.Parse(a[2]) >= 0) s.SetLength(long.Parse(a[2])); return "ok"; } finally { try { s.Close(); } catch (Exception) { } } }
      case "fill": { var t = DateTime.Now; int files = 0, blocks = 0; string e = ""; foreach (int z in new int[] { 64, 8, 1 }) while (true) { try { using (var s = new FileStream(a[1] + files, FileMode.Create)) s.Write(Data(files, z * 4096), 0, z * 4096); files++; blocks += z; } catch (Exception x) { e = x.Message; try { File.Delete(a[1] + files); } catch (Exception) { } break; } } return files + " files, " + blocks + " blocks in " + (int)(DateTime.Now - t).TotalMilliseconds + " ms, then " + e; }
      case "isdir": return Directory.Exists(a[1]) ? "yes" : "no";
      case "reserve": using (var s = new FileStream(a[1], FileMode.Create, FileAccess.ReadWrite)) { long z = long.Parse(a[2]); int n = int.Parse(a[4]); bool ok = SetFileInformationByHandle(s.SafeFileHandle, 5, ref z, 8); int e = Marshal.GetLastWin32Error(); s.Write(Data(int.Parse(a[3]), n), 0, n); return ok ? "ok" : "error " + e; }
      case "shorter": return Shorter(a[1], int.Parse(a[2]), int.Parse(a[3]), int.Parse(a[4]), a[5]);
      case "append": return Append(a[1], int.Parse(a[2]), int.Parse(a[3]));
      case "small": return Small(a[1], int.Parse(a[2]));
      case "race": return Race(a[1], int.Parse(a[2]));
      case "hotplug": return Hotplug(a[1]);
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
