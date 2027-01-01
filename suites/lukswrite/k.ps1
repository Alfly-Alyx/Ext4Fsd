# dot-sourced by go.ps1
Add-Type -ReferencedAssemblies System.Core @'
using System; using System.IO; using System.IO.MemoryMappedFiles; using System.Runtime.InteropServices; using System.Security.Cryptography; using System.ComponentModel; using Microsoft.Win32.SafeHandles; using System.Threading; using System.Collections.Generic;
public static class K {
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr sec, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool WriteFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32", SetLastError=true)] static extern bool ReadFile(SafeFileHandle h, IntPtr b, int n, out int r, ref NativeOverlapped ov);
  [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, IntPtr n, uint t, uint p);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool MoveFileExW(string a, string b, uint f);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
  [DllImport("ntdll")] static extern int NtSetEaFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n);
  static SafeFileHandle Open(string p, uint a, uint d, uint f) { var h = CreateFileW(p, a, 7, IntPtr.Zero, d, f, IntPtr.Zero); if (h.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error()); return h; }
  public static int Send(string path, int command, byte[] key) { var q = new byte[96]; BitConverter.GetBytes(0x454B4559).CopyTo(q, 0); BitConverter.GetBytes(command).CopyTo(q, 4); if (key != null) { BitConverter.GetBytes(key.Length).CopyTo(q, 8); key.CopyTo(q, 12); }
    var o = new byte[96]; int r; using (var h = Open(path, 0, 3, 0x02000000)) return DeviceIoControl(h, 0x920D0, q, 96, o, 96, out r, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public static int Move(string a, string b, uint f) { return MoveFileExW(a, b, f) ? 0 : Marshal.GetLastWin32Error(); }
  public static int Link(string a, string b) { return CreateHardLinkW(a, b, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  public static string Ea(string p, string name, string value) { var b = new byte[8 + name.Length + 1 + value.Length]; b[5] = (byte)name.Length; b[6] = (byte)value.Length; System.Text.Encoding.ASCII.GetBytes(name).CopyTo(b, 8); System.Text.Encoding.ASCII.GetBytes(value).CopyTo(b, 9 + name.Length); using (var h = Open(p, 0x40000000, 3, 0)) return NtSetEaFile(h, new IntPtr[2], b, b.Length).ToString("x"); }
  public static string Sha(byte[] b) { using (var s = SHA256.Create()) return BitConverter.ToString(s.ComputeHash(b)).Replace("-", "").ToLower(); }
  public static string Hash(string p) { using (var s = SHA256.Create()) using (var f = new FileStream(p, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) return BitConverter.ToString(s.ComputeHash(f)).Replace("-", "").ToLower(); }
  static byte[] Direct(string p, long len) { IntPtr b = VirtualAlloc(IntPtr.Zero, (IntPtr)1048576, 0x3000, 4); var o = new byte[len]; using (var h = Open(p, 0x80000000, 3, 0x20000000)) for (long at = 0; at < len; ) { int r; var ov = new NativeOverlapped(); ov.OffsetLow = (int)at; if (!ReadFile(h, b, 1048576, out r, ref ov)) throw new Win32Exception(Marshal.GetLastWin32Error()); if (r == 0) break; Marshal.Copy(b, o, (int)at, (int)Math.Min(r, len - at)); at += r; } VirtualFree(b, IntPtr.Zero, 0x8000); return o; }
  [DllImport("kernel32")] static extern bool VirtualFree(IntPtr a, IntPtr n, uint t);
  static int Differ(byte[] a, byte[] b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return i; return -1; }
  // every thread changes files of its own at random, in all the ways, and compares them with a copy in memory
  public static Dictionary<string, string> Sums; public static long Ops; public static bool Maps = true;   // without the disk, a mapped page stops the whole program
  public static string Storm(string dir, int threads, int seconds, int max) { var err = new List<string>(); Sums = new Dictionary<string, string>(); Ops = 0; var end = DateTime.Now.AddSeconds(seconds); var ts = new List<Thread>();
    for (int t = 0; t < threads; t++) { int id = t; var th = new Thread(() => { string what = ""; try { var r = new Random(id * 77 + 5); IntPtr raw = VirtualAlloc(IntPtr.Zero, (IntPtr)262144, 0x3000, 4); var path = new string[3]; var data = new byte[3][]; for (int i = 0; i < 3; i++) { path[i] = dir + "\\storm " + id + " " + i + ".bin"; data[i] = new byte[0]; File.WriteAllBytes(path[i], data[i]); }
        while (DateTime.Now < end) { int i = r.Next(3), op = r.Next(9); if (op == 6 && !Maps) op = 5; var d = data[i]; var p = path[i]; int o = r.Next(0, Math.Min(max, d.Length + 20000)), n = r.Next(1, 100000); if (o + n > max) n = Math.Max(1, max - o); var b = new byte[n]; r.NextBytes(b); what = p + " op " + op + " at " + o + " length " + n + " size " + d.Length;
          if (op <= 2) { using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, op == 2 ? FileOptions.WriteThrough : 0)) { f.Seek(o, SeekOrigin.Begin); f.Write(b, 0, n); } if (o + n > d.Length) Array.Resize(ref d, o + n); b.CopyTo(d, o); }
          else if (op <= 4) { o &= ~511; n = Math.Min((n + 511) & ~511, 262144); b = new byte[n]; r.NextBytes(b); Marshal.Copy(b, 0, raw, n); int x; var ov = new NativeOverlapped(); ov.OffsetLow = o; using (var h = Open(p, 0xC0000000, 3, 0x20000000)) if (!WriteFile(h, raw, n, out x, ref ov) || x != n) throw new Win32Exception(Marshal.GetLastWin32Error()); if (o + n > d.Length) Array.Resize(ref d, o + n); b.CopyTo(d, o); }
          else if (op == 5) { using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) f.SetLength(o); Array.Resize(ref d, o); }
          else if (op == 6 && d.Length > 0) { o = r.Next(d.Length); n = Math.Min(n, d.Length - o); using (var f = new FileStream(p, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) using (var m = MemoryMappedFile.CreateFromFile(f, null, 0, MemoryMappedFileAccess.ReadWrite, HandleInheritability.None, false)) using (var v = m.CreateViewAccessor(o, n)) { v.WriteArray(0, b, 0, n); if ((n & 1) == 0) v.Flush(); } Array.Copy(b, 0, d, o, n); }
          else if (op == 7) { File.WriteAllBytes(p, b); d = b; }
          else { var g = (n & 1) == 0 ? Direct(p, d.Length) : File.ReadAllBytes(p); if (g.Length != d.Length) throw new Exception("length " + g.Length); int w = Differ(g, d, d.Length); if (w >= 0) throw new Exception("wrong at " + w); }
          data[i] = d; Interlocked.Increment(ref Ops); }
        for (int i = 0; i < 3; i++) { what = path[i] + " end"; var g = File.ReadAllBytes(path[i]); if (Sha(g) != Sha(data[i])) throw new Exception("wrong"); lock (Sums) Sums[path[i]] = Sha(data[i]); }
      } catch (Exception e) { lock (err) err.Add(what + ": " + e.Message); } }); ts.Add(th); th.Start(); }
    foreach (var th in ts) th.Join(); return err.Count == 0 ? "ok" : string.Join(" ; ", err.ToArray()); }
  public static System.Threading.Tasks.Task<string> StormLater(string dir, int threads, int seconds, int max) { return System.Threading.Tasks.Task.Run(() => Storm(dir, threads, seconds, max)); }
  // files whose content depends on their name: written, flushed, closed, then counted
  public static int[] Done; static volatile bool stop; static List<Thread> writers; public static List<string> Errors;
  public static byte[] Content(string name) { using (var s = SHA256.Create()) { var h = s.ComputeHash(System.Text.Encoding.ASCII.GetBytes(name)); var b = new byte[1 + BitConverter.ToUInt32(h, 0) % 60000]; for (int k = 0; k * 32 < b.Length; k++) { h = s.ComputeHash(System.Text.Encoding.ASCII.GetBytes(name + " " + k)); Array.Copy(h, 0, b, k * 32, Math.Min(32, b.Length - k * 32)); } return b; } }
  public static void Write(string[] dirs, int threads) { stop = false; Done = new int[dirs.Length * threads]; Each = threads; Errors = new List<string>(); writers = new List<Thread>();
    for (int t = 0; t < Done.Length; t++) { int id = t; string dir = dirs[t / threads]; var th = new Thread(() => { try { for (int i = 1; !stop; i++) { var n = (id % threads) + "-" + i + ".bin"; var b = Content(n); using (var f = new FileStream(dir + "\\" + n, FileMode.CreateNew)) { f.Write(b, 0, b.Length); f.Flush(true); } Thread.VolatileWrite(ref Done[id], i); Thread.Sleep(30); } } catch (Exception e) { lock (Errors) Errors.Add(id + ": " + e.Message); } }); writers.Add(th); th.Start(); } }
  // "" if they all ended in time
  public static string StopIn(int seconds) { stop = true; var end = DateTime.Now.AddSeconds(seconds); int n = 0; foreach (var t in writers) { var w = end - DateTime.Now; if (!t.Join(w > TimeSpan.Zero ? w : TimeSpan.Zero)) n++; } return n == 0 ? "" : n + " writers didn't end"; }
  static int Each; public static string Counts(int d) { var r = new string[Each]; for (int i = 0; i < Each; i++) r[i] = Thread.VolatileRead(ref Done[d * Each + i]).ToString(); return string.Join(",", r); }
  public static string Stop() { stop = true; foreach (var t in writers) t.Join(); return Errors.Count == 0 ? "ok" : string.Join(" ; ", Errors.ToArray()); }
}
'@
