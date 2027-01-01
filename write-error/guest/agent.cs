using System; using System.IO; using System.IO.Ports; using System.Text; using System.Threading; using System.Diagnostics; using System.Collections.Generic;
using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
// Runs the commands which the host sends on the serial port, each in its own thread, so that a blocked one does not stop the others.
public static class Agent {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool FlushFileBuffers(SafeFileHandle h);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode, EntryPoint="CreateFileW")] static extern IntPtr CreateRaw(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true, EntryPoint="WriteFile")] static extern bool WriteRaw(IntPtr h, IntPtr b, int n, out int w, IntPtr o);
  [DllImport("kernel32", SetLastError=true, EntryPoint="FlushFileBuffers")] static extern bool FlushRaw(IntPtr h);
  [DllImport("kernel32", SetLastError=true, EntryPoint="ReadFile")] static extern bool ReadRaw(IntPtr h, IntPtr b, int n, out int r, IntPtr o);
  [DllImport("ntdll")] static extern uint NtClose(IntPtr h);
  static SerialPort port; static object wl = new object(); static Dictionary<string, FileStream> open = new Dictionary<string, FileStream>();
  static void Say(string s) { s = s.Replace("\r", " ").Replace("\n", " "); lock (wl) port.Write(s + "\n"); }
  // same formula as in run.py
  public static byte[] Data(int seed, int n) { var b = new byte[n]; for (int i = 0; i < n; i++) b[i] = (byte)(i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)); if (seed >= 1000) Array.Clear(b, 0, n / 2); return b; }
  static bool Same(byte[] x, byte[] y) { if (x.Length != y.Length) return false; for (int i = 0; i < x.Length; i++) if (x[i] != y[i]) return false; return true; }
  static SafeFileHandle Vol(string l) { var h = CreateFileW(@"\\.\" + l + ":", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h.IsInvalid) throw new Exception("open volume error " + Marshal.GetLastWin32Error()); return h; }
  static string Io(SafeFileHandle h, string n, uint c) { int r; return DeviceIoControl(h, c, null, 0, null, 0, out r, IntPtr.Zero) ? n + " ok" : n + " error " + Marshal.GetLastWin32Error(); }
  static string Flush(string l) { using (var h = Vol(l)) return FlushFileBuffers(h) ? "ok" : "error " + Marshal.GetLastWin32Error(); }
  static string Write(string f, int seed, int n, string mode) { var s = new FileStream(f, FileMode.Create, FileAccess.ReadWrite, FileShare.ReadWrite); int from = mode == "hole" ? n / 2 : 0; s.Seek(from, SeekOrigin.Begin); s.Write(Data(seed, n), from, n - from);
    if (mode == "keep") { s.Flush(true); lock (open) open[f] = s; } else s.Close(); return "ok"; }
  // a file written through the cache, closed (or still open), then a part of it read without the cache as an antivirus does: is the rest still there?
  static string Mix(string f, int seed, int n, bool keep) { var d = Data(seed, n); int w; IntPtr h = CreateRaw(f, 0xC0000000, 7, IntPtr.Zero, 2, 0, IntPtr.Zero); if (h == new IntPtr(-1)) return "create ERROR " + Marshal.GetLastWin32Error(); string o = "write " + E(WriteRaw(h, Buf(seed, n), n, out w, IntPtr.Zero)); if (!keep) NtClose(h);
    IntPtr c = CreateRaw(f, 0x80000000, 7, IntPtr.Zero, 3, 0, IntPtr.Zero), r = CreateRaw(f, 0x80000000, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); IntPtr m = Marshal.AllocHGlobal(32768 + 4096), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); o += ", read without the cache " + E(ReadRaw(r, b, 32768, out w, IntPtr.Zero)); var g = new byte[32768]; Marshal.Copy(b, g, 0, 32768); int bad = 0; for (int i = 0; i < g.Length; i++) if (g[i] != d[i]) bad++;
    NtClose(r); NtClose(c); if (keep) NtClose(h); return o + " wrong bytes " + bad + ", read back " + (Same(File.ReadAllBytes(f), d) ? "same" : "DIFFERENT"); }
  static string E(bool ok) { return ok ? "ok" : "ERROR " + Marshal.GetLastWin32Error(); }
  // writes a file with the Windows functions and tells what each of them returned
  static string Raw(string f, int seed, int n, string mode) { var o = new StringBuilder(); var t = DateTime.Now; uint fl = mode == "through" ? 0x80000000 : mode == "nobuf" ? 0x20000000u : 0;
    IntPtr h = CreateRaw(f, 0xC0000000, 3, IntPtr.Zero, 2, fl, IntPtr.Zero); if (h == new IntPtr(-1)) return "create ERROR " + Marshal.GetLastWin32Error();
    IntPtr m = Marshal.AllocHGlobal(1 << 20 | 4096), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); var d = Data(seed, n); int bad = 0; string first = "";
    for (int i = 0; i < n; i += 1 << 20) { int w, c = Math.Min(1 << 20, n - i); Marshal.Copy(d, i, b, Math.Min(c, (1 << 20) - 0)); if (!WriteRaw(h, b, c, out w, IntPtr.Zero)) { if (bad++ == 0) first = " first ERROR " + Marshal.GetLastWin32Error() + " at " + i; } }
    o.Append("write failed=" + bad + first); if (mode == "lazy") Thread.Sleep(20000);
    if (mode != "close") { o.Append(", flush " + E(FlushRaw(h))); o.Append(", flush again " + E(FlushRaw(h))); }
    o.Append(", close 0x" + NtClose(h).ToString("x")); 
    if (mode == "close") { h = CreateRaw(f, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (h == new IntPtr(-1)) o.Append(", open ERROR " + Marshal.GetLastWin32Error()); else { o.Append(", opened again, flush " + E(FlushRaw(h)) + ", close 0x" + NtClose(h).ToString("x")); } }
    try { o.Append(", read back " + (Same(File.ReadAllBytes(f), d) ? "same" : "DIFFERENT")); } catch (Exception e) { o.Append(", read back EXCEPTION " + e.Message); }
    return o + " (" + (int)(DateTime.Now - t).TotalSeconds + " s)"; }
  static string Copy(string l, int files, int n) { Directory.CreateDirectory("C:\\src"); var o = new StringBuilder(); int bad = 0; string worst = "";
    for (int i = 1; i <= files; i++) { string c = "C:\\src\\c" + i; if (!File.Exists(c)) File.WriteAllBytes(c, Data(i, n)); }
    for (int i = 1; i <= files; i++) { try { File.Copy("C:\\src\\c" + i, l + ":\\c" + i); } catch (Exception e) { bad++; worst = " last: " + e.Message; } }
    o.Append(files + " copies, reported as failed=" + bad + worst + ", read back DIFFERENT:"); 
    for (int i = 1; i <= files; i++) try { if (!Same(File.ReadAllBytes(l + ":\\c" + i), Data(i, n))) o.Append(" c" + i); } catch (Exception e) { o.Append(" c" + i + "(" + e.Message + ")"); }
    return o.ToString(); }
  // FSCTL_INVALIDATE_VOLUMES while a file is open and its data still in the cache, then writes with the old handle
  static IntPtr kept; static IntPtr Buf(int seed, int n) { var b = Marshal.AllocHGlobal(n); Marshal.Copy(Data(seed, n), 0, b, n); return b; }
  static string Inval(string l, string dev, int n) { int w, r; kept = CreateRaw(l + ":\\kept", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (kept == new IntPtr(-1)) return "open ERROR " + Marshal.GetLastWin32Error();
    using (var v = Vol(l)) using (var d = CreateFileW(dev, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (d.IsInvalid) return "driver ERROR " + Marshal.GetLastWin32Error();
      string o = "write " + E(WriteRaw(kept, Buf(61, n), n, out w, IntPtr.Zero)); return o + ", invalidate " + E(DeviceIoControl(d, 0x90054, BitConverter.GetBytes(v.DangerousGetHandle().ToInt64()), 8, null, 0, out r, IntPtr.Zero)); } }
  // forced dismount while the cache, a noncached handle and a mapped view of three files are written all the time, which goes on afterwards
  static volatile bool hotEnd; static List<Thread> hot; static long[] hotOk, hotBad; static string[] hotErr;
  static string Hot(string l, int n) { hotEnd = false; hot = new List<Thread>(); hotOk = new long[3]; hotBad = new long[3]; hotErr = new string[3]; var ready = new CountdownEvent(3);
    for (int k = 0; k < 3; k++) { int id = k; var t = new Thread(() => { bool sig = false; try { string f = l + ":\\hot" + id; IntPtr h = CreateRaw(f, 0xC0000000, 3, IntPtr.Zero, 3, id == 1 ? 0x20000000u : 0, IntPtr.Zero); if (h == new IntPtr(-1)) throw new Exception("open " + Marshal.GetLastWin32Error());
        var mm = id == 2 ? System.IO.MemoryMappedFiles.MemoryMappedFile.CreateFromFile(new FileStream(new SafeFileHandle(h, false), FileAccess.ReadWrite), null, n, System.IO.MemoryMappedFiles.MemoryMappedFileAccess.ReadWrite, null, HandleInheritability.None, true) : null; var view = mm == null ? null : mm.CreateViewAccessor(0, n);
        IntPtr m = Marshal.AllocHGlobal(65536 + 4096), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); var d = Data(70 + id, n); var r = new Random(id); ready.Signal(); sig = true;
        while (!hotEnd) { int i = r.Next(n / 65536) * 65536, w; if (view != null) { view.WriteArray(i, d, i, 65536); view.Flush(); hotOk[id]++; }
          else { Marshal.Copy(d, i, b, 65536); var o = new NativeOverlapped { OffsetLow = i }; var po = Marshal.AllocHGlobal(Marshal.SizeOf(o)); Marshal.StructureToPtr(o, po, false); if (WriteRaw(h, b, 65536, out w, po)) hotOk[id]++; else { if (hotBad[id]++ == 0) hotErr[id] = "error " + Marshal.GetLastWin32Error(); Thread.Sleep(5); } Marshal.FreeHGlobal(po); } }
        if (view != null) { view.Dispose(); mm.Dispose(); } NtClose(h); } catch (Exception e) { hotBad[id]++; hotErr[id] = e.Message; if (!sig) ready.Signal(); } }); t.IsBackground = true; t.Start(); hot.Add(t); }
    ready.Wait(); Thread.Sleep(2000 + new Random().Next(1000)); string before = string.Join("/", hotOk); var t0 = DateTime.Now; string res; using (var v = Vol(l)) res = Io(v, "dismount", 0x90020); return res + " in " + (int)(DateTime.Now - t0).TotalMilliseconds + " ms, writes before " + before; }
  static string HotStop() { string ok = string.Join("/", hotOk); hotEnd = true; int stuck = 0; foreach (var t in hot) if (!t.Join(60000)) stuck++; return "writes " + ok + ", refused " + string.Join("/", hotBad) + " (" + string.Join("; ", hotErr) + "), stuck " + stuck; }
  // appends parts to a new file opened for write-through, and leaves it open: what is on the disk at this moment?
  static string Append(string f, int seed, int parts, int part, uint fl) { kept = CreateRaw(f, 0xC0000000, 3, IntPtr.Zero, 2, 0x80000000 | fl, IntPtr.Zero); if (kept == new IntPtr(-1)) return "create ERROR " + Marshal.GetLastWin32Error();
    IntPtr m = Marshal.AllocHGlobal(part + 4096), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); var d = Data(seed, parts * part); string o = "";
    for (int i = 0; i < parts; i++) { int w; Marshal.Copy(d, i * part, b, part); if (!WriteRaw(kept, b, part, out w, IntPtr.Zero)) o += " ERROR " + Marshal.GetLastWin32Error(); } return "written" + o; }
  // many small writes through the handle that was kept: in place (same bytes) or at the end of the file
  static string Small2(int count, int part, bool end) { int bad = 0, w; long p; IntPtr m = Marshal.AllocHGlobal(part + 4096), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); Marshal.Copy(Data(5, part), 0, b, part);
    var t = System.Diagnostics.Stopwatch.StartNew(); for (int i = 0; i < count; i++) { if (!SetFilePointerEx(kept, 0, out p, end ? 2 : 0) || !WriteRaw(kept, b, part, out w, IntPtr.Zero)) bad++; }
    return count + " writes in " + t.ElapsedMilliseconds + " ms, failed=" + bad; }
  [DllImport("kernel32", SetLastError = true)] static extern bool SetFilePointerEx(IntPtr h, long d, out long p, int how);
  static string Old(int n) { int w; string o = "old handle: write " + E(WriteRaw(kept, Buf(62, n), n, out w, IntPtr.Zero)); return o + ", flush " + E(FlushRaw(kept)); }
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
  [DllImport("cfgmgr32", CharSet=CharSet.Unicode)] static extern int CM_Locate_DevNodeW(out uint i, string id, uint f);
  [DllImport("cfgmgr32", CharSet=CharSet.Unicode)] static extern int CM_Query_And_Remove_SubTreeW(uint i, out int why, StringBuilder name, int len, uint f);
  // the disk refuses some writes: what does each of these requests do with the data which is still in the cache?
  static string Ask(string how, string l, string f, string id) { int r; uint share = how == "alone" ? 0u : 3u;
    if (how == "nobuf") { IntPtr h = CreateRaw(f, 0x80000000, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); if (h == new IntPtr(-1)) return "open " + E(false); IntPtr m = Marshal.AllocHGlobal(8192), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); string o = "open ok, read " + E(ReadRaw(h, b, 4096, out r, IntPtr.Zero)); NtClose(h); return o; }
    if (how == "part") { // one sector in a page of each 64 KiB, with the same data: the flush before it is partial, then the page is purged
      int seed = int.Parse(id.Split(',')[0]), n = int.Parse(id.Split(',')[1]), bad = 0, last = 0; IntPtr h = CreateRaw(f, 0xC0000000, 7, IntPtr.Zero, 3, 0x20000000, IntPtr.Zero); if (h == new IntPtr(-1)) return "open " + E(false); IntPtr m = Marshal.AllocHGlobal(8192), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); var d = Data(seed, n);
      for (int i = 512; i < n; i += 65536) { long p; Marshal.Copy(d, i, b, 512); if (!SetFilePointerEx(h, i, out p, 0) || !WriteRaw(h, b, 512, out r, IntPtr.Zero)) { bad++; last = Marshal.GetLastWin32Error(); } } NtClose(h); return bad == 0 ? "ok" : "ERROR " + last + ", " + bad + " of " + n / 65536; }
    if (how == "remove") { uint i; int why = 0; var s = new StringBuilder(300); int c = CM_Locate_DevNodeW(out i, id, 0); if (c != 0) return "no device " + c; c = CM_Query_And_Remove_SubTreeW(i, out why, s, 300, 1); return c == 0 ? "ACCEPTED" : "refused " + c + " veto " + why + " " + s; }
    for (int k = 0; ; k++) { string o; using (var v = CreateFileW(@"\\.\" + l + ":", 0xC0000000, share, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (v.IsInvalid) o = "open " + E(false);
        else if (how == "direct") { var b = new byte[512]; o = "open ok, read " + E(ReadVol(v, b, 512, out r, IntPtr.Zero)); long p; SetVol(v, 0, out p, 0); o += ", write " + E(WriteVol(v, b, 512, out r, IntPtr.Zero)); }
        else o = how == "alone" ? "open ok" : Io(v, "lock", 0x90018); }
      if (k == 20 || !(o.EndsWith(" 5") || o.EndsWith(" 32"))) return o + (k > 0 ? " (try " + (k + 1) + ")" : ""); Thread.Sleep(500); } }
  [DllImport("kernel32", SetLastError=true, EntryPoint="ReadFile")] static extern bool ReadVol(SafeFileHandle h, byte[] b, int n, out int r, IntPtr o);
  [DllImport("kernel32", SetLastError=true, EntryPoint="WriteFile")] static extern bool WriteVol(SafeFileHandle h, byte[] b, int n, out int w, IntPtr o);
  [DllImport("kernel32", SetLastError=true, EntryPoint="SetFilePointerEx")] static extern bool SetVol(SafeFileHandle h, long d, out long p, int how);
  static string Keep(string how, string l, string f, int seed, int n, string id) { int w; var b = Buf(seed, n); IntPtr h = CreateRaw(f, 0xC0000000, 7, IntPtr.Zero, 2, 0, IntPtr.Zero); if (h == new IntPtr(-1)) return "create " + E(false);
    string o = "write " + E(WriteRaw(h, b, n, out w, IntPtr.Zero)); NtClose(h); if (how == "part") Thread.Sleep(12000); return o + ", " + how + ": " + Ask(how, l, f, id); }
  // one step with a file that Windows believes to be on the disk; the handle that wrote it stays open (kept)
  static string Lost(string how, string f, int seed, int n) { int r; var d = Data(seed, n);
    if (how == "open") { kept = CreateRaw(f, 0xC0000000, 7, IntPtr.Zero, 2, 0, IntPtr.Zero); return kept == new IntPtr(-1) ? "create " + E(false) : "write " + E(WriteRaw(kept, Buf(seed, n), n, out r, IntPtr.Zero)); }
    if (how == "flush") return E(FlushRaw(kept));
    if (how == "close") return "0x" + NtClose(kept).ToString("x");
    IntPtr h = CreateRaw(f, 0xC0000000, 7, IntPtr.Zero, 4, how == "through" ? 0x80000000 : 0x20000000, IntPtr.Zero); if (h == new IntPtr(-1)) return "open " + E(false); string o;
    if (how == "through") o = E(WriteRaw(h, Buf(seed, n), n, out r, IntPtr.Zero));
    else { IntPtr m = Marshal.AllocHGlobal(8192), b = new IntPtr((m.ToInt64() + 4095) & ~4095L); var x = new byte[4096]; int good = 0, old = 0, bad = 0, last = 0;
      for (int i = 0; i < n; i += 4096) { if (!ReadRaw(h, b, 4096, out r, IntPtr.Zero)) { long p; last = Marshal.GetLastWin32Error(); bad++; SetFilePointerEx(h, i + 4096, out p, 0); continue; } Marshal.Copy(b, x, 0, 4096); bool same = true; for (int k = 0; k < 4096; k++) if (x[k] != d[i + k]) same = false; if (same) good++; else old++; }
      o = good + " pages good, " + old + " old, " + bad + " refused (" + last + ")"; }
    NtClose(h); return o; }
  static string Ps(string b64) { var p = new Process(); p.StartInfo = new ProcessStartInfo("powershell.exe", "-NoProfile -ExecutionPolicy Bypass -EncodedCommand " + b64) { UseShellExecute = false, RedirectStandardOutput = true }; p.Start(); string o = p.StandardOutput.ReadToEnd(); p.WaitForExit(); return o.Trim(); }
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
      case "hotplug": return Hotplug(a[1]);
      case "mix": return Mix(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4] == "open");
      case "ask": return Ask(a[1], a[2], a[3], a[4]);
      case "keep": return Keep(a[1], a[2], a[3], int.Parse(a[4]), int.Parse(a[5]), a[6]);
      case "raw": return Raw(a[1], int.Parse(a[2]), int.Parse(a[3]), a[4]);
      case "copy": return Copy(a[1], int.Parse(a[2]), int.Parse(a[3]));
      case "append": return Append(a[1], int.Parse(a[2]), int.Parse(a[3]), int.Parse(a[4]), a[5] == "nobuf" ? 0x20000000u : 0);
      case "inval": return Inval(a[1], a[2], int.Parse(a[3]));
      case "hot": return Hot(a[1], int.Parse(a[2]));
      case "hotstop": return HotStop();
      case "old": return Old(int.Parse(a[1]));
      case "small2": return Small2(int.Parse(a[1]), int.Parse(a[2]), a[3] == "end");
      case "oldclose": return "0x" + NtClose(kept).ToString("x");
      case "volflush": return Flush(a[1]);
      case "lost": return Lost(a[1], a[2], int.Parse(a[3]), int.Parse(a[4]));
      case "ps": return Ps(a[1]);
    } return "unknown command"; }
  public static void Run(string hello) {
    port = new SerialPort("COM1", 115200); port.Encoding = Encoding.UTF8; port.NewLine = "\n"; port.ReadBufferSize = 65536; port.Open(); Say("HELLO " + hello);
    while (true) { var a = port.ReadLine().Trim().Split('|'); if (a.Length < 2) continue;
      var th = new Thread(() => { string r; try { var c = new string[a.Length - 1]; Array.Copy(a, 1, c, 0, c.Length); r = Do(c); } catch (Exception e) { r = "EXCEPTION " + e.Message; } Say("R|" + a[0] + "|" + r); }); th.IsBackground = true; th.Start(); } }
}
