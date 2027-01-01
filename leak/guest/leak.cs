using System; using System.IO; using System.IO.MemoryMappedFiles; using System.IO.Pipes; using System.Text; using System.Threading; using System.Diagnostics; using System.Collections.Generic;
using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles;
// What the system and the driver have allocated, and the operations that are repeated between two measures.
public static class Leak {
  [DllImport("ntdll")] static extern uint NtQuerySystemInformation(int c, IntPtr b, int n, out int r);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
  [DllImport("kernel32", SetLastError=true)] static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r, IntPtr ov);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateSymbolicLinkW(string l, string t, uint f);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool CreateHardLinkW(string l, string t, IntPtr s);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern int QueryDosDeviceW(string n, StringBuilder b, int m);
  [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr FindFirstFileW(string n, byte[] d);
  [DllImport("kernel32")] static extern bool FindClose(IntPtr h);
  [DllImport("ntdll")] static extern uint NtSetEaFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n);
  [DllImport("ntdll")] static extern uint NtQueryEaFile(SafeFileHandle h, IntPtr[] io, byte[] b, int n, bool one, IntPtr l, int ln, IntPtr i, bool restart);
  [DllImport("user32")] static extern int GetGuiResources(IntPtr p, int f);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowW(string c, string t);
  [DllImport("user32")] static extern IntPtr SendMessageTimeoutW(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint ms, out IntPtr r);
  static readonly IntPtr Z = IntPtr.Zero;
  static byte[] Q(int c, int n) { IntPtr p = Marshal.AllocHGlobal(n); int r; uint s = NtQuerySystemInformation(c, p, n, out r); var b = new byte[n]; Marshal.Copy(p, b, 0, n); Marshal.FreeHGlobal(p); if (s != 0) throw new Exception("query 0x" + s.ToString("x")); return b; }
  // tag:nonpaged blocks,bytes,paged blocks,bytes; then the counters of the driver
  static string Snap() { var b = Q(22, 1 << 20); int n = BitConverter.ToInt32(b, 0); var o = new StringBuilder();
    for (int i = 0; i < n; i++) { int k = 8 + i * 40; long pa = BitConverter.ToUInt32(b, k + 4) - (long)BitConverter.ToUInt32(b, k + 8), pb = BitConverter.ToInt64(b, k + 16), na = BitConverter.ToUInt32(b, k + 24) - (long)BitConverter.ToUInt32(b, k + 28), nb = BitConverter.ToInt64(b, k + 32);
      if (pa != 0 || na != 0) o.Append(BitConverter.ToString(b, k, 4).Replace("-", "") + ":" + na + "," + nb + "," + pa + "," + pb + ";"); }
    return o + "#" + Perf(); }
  static string Perf() { using (var h = CreateFileW(@"\\.\Ext2Fsd", 0, 3, Z, 3, 0, Z)) { if (h.IsInvalid) return "error " + Marshal.GetLastWin32Error(); var b = new byte[1012]; BitConverter.GetBytes(0x4556504D).CopyTo(b, 0); BitConverter.GetBytes(0x221F44).CopyTo(b, 8); int r;
      if (!DeviceIoControl(h, 0x221F44, b, b.Length, b, b.Length, out r, Z)) return "error " + Marshal.GetLastWin32Error(); var o = new List<string>(); for (int i = 0; i < 19; i++) o.Add("" + BitConverter.ToInt32(b, 436 + 4 * i)); return string.Join(",", o.ToArray()); } }
  static int Err(bool ok) { return ok ? 0 : Marshal.GetLastWin32Error(); }
  static Dictionary<string, int> seen;
  static void Got(string w) { int n; seen.TryGetValue(w, out n); seen[w] = n + 1; }
  static string Open(string f, uint acc, uint share, uint disp, uint fl) { using (var h = CreateFileW(f, acc, share, Z, disp, fl, Z)) return h.IsInvalid ? "error " + Marshal.GetLastWin32Error() : "ok"; }
  static void Dismount(string l) { using (var h = Agent.Vol(l)) { Got(Agent.Io(h, "lock", 0x90018)); Got(Agent.Io(h, "dismount", 0x90020)); } }
  static int serial = 0;
  static byte[] Ea(string name, string val) { var b = new byte[(8 + name.Length + 1 + val.Length + 3) & ~3]; b[5] = (byte)name.Length; b[6] = (byte)val.Length; Encoding.ASCII.GetBytes(name).CopyTo(b, 8); Encoding.ASCII.GetBytes(val).CopyTo(b, 9 + name.Length); return b; }
  static void One(string op, string l, int i) { string d = l + ":\\" + op, f = d + "\\f" + (++serial); int r;
    switch (op) {
      case "mount": Directory.GetFileSystemEntries(l + ":\\"); Dismount(l); break;
      case "damaged": Got("root " + Open(l + ":\\", 0x80000000, 7, 3, 0x02000000)); Dismount(l); break;
      case "denied": File.WriteAllBytes(f, new byte[100]); File.SetAttributes(f, FileAttributes.ReadOnly); Got("write " + Open(f, 0x40000000, 7, 3, 0)); Got("delete on close " + Open(f, 0x10000, 7, 3, 0x04000000)); break;
      case "owned": Got("read " + Open(d + "\\f" + serial % 2000, 0x80000000, 7, 3, 0)); Got("write " + Open(d + "\\f" + serial % 2000, 0x40000000, 7, 3, 0)); Got("delete on close " + Open(d + "\\f" + (serial + 1000) % 2000, 0x10000, 7, 3, 0x04000000)); break;
      case "volshare": Got("volume " + Open(@"\\.\" + l + ":", 0xC0000000, 1, 3, 0)); break;
      case "files": File.WriteAllBytes(f, new byte[5000]); using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { Got("exclusive " + Open(f, 0x80000000, 7, 3, 0)); s.SetLength(200000); s.Seek(150000, SeekOrigin.Begin); s.Write(new byte[3000], 0, 3000); s.Flush(true); s.SetLength(10); }
        Got("exists " + Open(f, 0x40000000, 7, 1, 0)); File.Move(f, f + "r"); File.SetLastWriteTime(f + "r", new DateTime(2020, 1, 1)); File.WriteAllBytes(f, new byte[10]); try { File.Replace(f, f + "r", null); } catch (Exception e) { Got("replace " + e.Message); } Directory.CreateDirectory(f + "d\\sub"); File.Move(f + "r", f + "d\\sub\\x"); Got(Directory.GetFiles(f + "d\\sub").Length + " moved"); Directory.Delete(f + "d", true); break;
      case "absent": Got("file " + Open(f, 0x80000000, 7, 3, 0)); Got("folder " + Open(d + "\\no" + serial + "\\x", 0x80000000, 7, 3, 0)); Got("bad name " + Open(d + "\\a*b", 0x80000000, 7, 3, 0)); break;
      case "list": { if (i == 0 && !File.Exists(d + "\\n2999")) for (int k = 0; k < 3000; k++) File.WriteAllBytes(d + "\\n" + k, new byte[1]); Got(Directory.GetFiles(d).Length + " files"); Got(Directory.GetFiles(d, "*7*").Length + " with 7"); IntPtr h = FindFirstFileW(d + "\\*", new byte[600]); FindClose(h); break; }
      case "ea": { File.WriteAllBytes(f, new byte[1]); using (var h = CreateFileW(f, 0xC0000000, 7, Z, 3, 0, Z)) { var io = new IntPtr[2]; foreach (var v in new[] { "A", "BB", "A" }) { var b = Ea(v, new string('v', 60 + 40 * v.Length)); Got("set 0x" + NtSetEaFile(h, io, b, b.Length).ToString("x")); } var o = new byte[2000]; Got("query 0x" + NtQueryEaFile(h, io, o, o.Length, false, Z, 0, Z, true).ToString("x")); Got("small 0x" + NtQueryEaFile(h, io, o, 20, false, Z, 0, Z, true).ToString("x")); } File.Delete(f); break; }
      case "links": { string t = d + "\\target"; File.WriteAllText(t, "abc"); Got("link " + Err(CreateSymbolicLinkW(f, "target", 0))); Got("read " + File.ReadAllText(f)); using (var h = CreateFileW(f, 0x80, 7, Z, 3, 0x02200000, Z)) { var o = new byte[2000]; Got("get " + Err(DeviceIoControl(h, 0x900A8, null, 0, o, 2000, out r, Z))); } File.Delete(f);
        Got("broken " + Err(CreateSymbolicLinkW(f + "b", "nothing", 0))); Got("open broken " + Open(f + "b", 0x80000000, 7, 3, 0)); File.Delete(f + "b"); Got("hard " + Err(CreateHardLinkW(f + "h", t, Z))); if (File.Exists(f + "h")) { File.AppendAllText(f + "h", "d"); File.Delete(f + "h"); } break; }
      case "slash": { string t = d + "\\folder", k = d + "\\l"; if (i == 0) { Directory.CreateDirectory(t); File.WriteAllBytes(t + "\\x", new byte[1]); if (!Directory.Exists(k)) Got("link " + Err(CreateSymbolicLinkW(k, "folder", 1))); } foreach (var n in new[] { "", "\\", "\\x" }) Got("open l" + n + " " + Open(k + n, 0x80000000, 7, 3, 0x02000000)); break; }
      case "unlink": Got("link " + Err(CreateSymbolicLinkW(f, "nothing", 0))); using (var h = CreateFileW(f, 0xC0000000, 7, Z, 3, 0x02200000, Z)) { var b = new byte[8]; BitConverter.GetBytes(0xA000000C).CopyTo(b, 0); Got("delete the point " + Err(DeviceIoControl(h, 0x900AC, b, 8, null, 0, out r, Z))); } Got("left " + Open(f, 0x80, 7, 3, 0x02200000)); if (seen.ContainsKey("left ok")) File.Delete(f); break;
      case "io": File.WriteAllBytes(f, new byte[100000]); using (var m = MemoryMappedFile.CreateFromFile(f, FileMode.Open)) using (var v = m.CreateViewAccessor()) { v.Write(5000, 7); v.Flush(); }
        using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 4096, FileOptions.Asynchronous)) { s.Lock(0, 100); var a = s.BeginRead(new byte[50000], 0, 50000, null, null); s.EndRead(a); s.Unlock(0, 100); s.Lock(200, 10); }
        using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite, 8, (FileOptions)0x20000000 | FileOptions.WriteThrough)) { Got("unbuffered " + (s.Read(new byte[65536], 0, 65536) > 0)); }
        using (var w = new FileSystemWatcher(d)) { w.Created += delegate { }; w.EnableRaisingEvents = true; File.Delete(f); File.WriteAllBytes(f, new byte[1]); } File.Delete(f); break;
      case "query": { var v = new DriveInfo(l); Got(v.DriveFormat + " " + (v.TotalFreeSpace > 0)); string t = d + "\\q"; if (!File.Exists(t)) File.WriteAllBytes(t, new byte[50000]); try { File.GetAccessControl(t); Got("security ok"); } catch (Exception e) { Got("security " + e.GetType().Name); } File.SetAttributes(t, FileAttributes.Hidden); File.SetAttributes(t, FileAttributes.Normal);
        using (var h = CreateFileW(t, 0xC0000000, 7, Z, 3, 0, Z)) { var o = new byte[4096]; Got("extents " + Err(DeviceIoControl(h, 0x90073, new byte[8], 8, o, 4096, out r, Z))); Got("unknown fsctl " + Err(DeviceIoControl(h, 0x9BFF8, null, 0, o, 4096, out r, Z))); Got("unknown ioctl " + Err(DeviceIoControl(h, 0x222FFC, null, 0, o, 4096, out r, Z))); }
        using (var h = Agent.Vol(l)) { var o = new byte[70000]; Got("bitmap " + Err(DeviceIoControl(h, 0x9006F, new byte[8], 8, o, o.Length, out r, Z))); Got("length " + Err(DeviceIoControl(h, 0x7405C, null, 0, o, 8, out r, Z))); Got("locked by files " + Err(DeviceIoControl(h, 0x90018, null, 0, null, 0, out r, Z))); DeviceIoControl(h, 0x9001C, null, 0, null, 0, out r, Z); } break; }
      case "small": try { File.WriteAllBytes(f, new byte[20000]); using (var s = new FileStream(f, FileMode.Open)) { s.WriteByte(1); s.Flush(true); } Got("written"); } catch (Exception e) { Got(e.GetType().Name); } break;
      case "pipe": using (var p = new NamedPipeClientStream(".", "EXT2MGR_PSRV", PipeDirection.InOut)) { p.Connect(20000); var b = new byte[24]; BitConverter.GetBytes(0xBAD0BAD8).CopyTo(b, 0); BitConverter.GetBytes(0xBAD00001).CopyTo(b, 8); BitConverter.GetBytes(24).CopyTo(b, 12); b[20] = (byte)'C'; p.Write(b, 0, 24); var o = new byte[4096]; Got("answer " + (p.Read(o, 0, 4096) > 0)); } Thread.Sleep(20); break;
      case "refresh": { IntPtr w = FindWindowW(null, "Ext2 Volume Manager"), x; if (w == Z) { Got("no window"); break; } Got("refreshed " + (SendMessageTimeoutW(w, 0x111, new IntPtr(32774), Z, 2, 60000, out x) != Z)); break; }
      default: throw new Exception("unknown operation " + op);
    } }
  static string Repeat(string op, string l, int n) { seen = new Dictionary<string, int>(); SafeFileHandle keep = null; if (op == "volshare") keep = Agent.Vol(l); if (l != "-" && op != "mount" && op != "damaged" && op != "volshare") Directory.CreateDirectory(l + ":\\" + op); var t = DateTime.Now;
    for (int i = 0; i < n; i++) try { One(op, l, i); } catch (Exception e) { Got("EXCEPTION " + e.Message); }
    if (keep != null) keep.Dispose(); var o = new List<string>(); foreach (var x in seen) o.Add(x.Value + "x " + x.Key); return string.Join(", ", o.ToArray()) + " (" + (int)(DateTime.Now - t).TotalSeconds + " s)"; }
  // raw key, offset in bytes: unlocks the volume, reads it, locks it again
  static string Luks(string l, string key, long off, int n) { var t = new StringBuilder(300); QueryDosDeviceW(l + ":", t, 300); int vol = int.Parse(t.ToString().Substring("\\Device\\HarddiskVolume".Length)); seen = new Dictionary<string, int>();
    using (var h = CreateFileW(@"\\.\Ext2Fsd", 0, 3, Z, 3, 0, Z)) for (int i = 0; i < n; i++) foreach (int cmd in new[] { 3, 4 }) { var b = new byte[128]; int r; BitConverter.GetBytes(0x4C554B53).CopyTo(b, 0); BitConverter.GetBytes(cmd).CopyTo(b, 4); BitConverter.GetBytes(vol).CopyTo(b, 8);
        if (cmd == 3) { BitConverter.GetBytes(off).CopyTo(b, 24); BitConverter.GetBytes(512).CopyTo(b, 48); BitConverter.GetBytes(64).CopyTo(b, 52); for (int k = 0; k < 64; k++) b[56 + k] = Convert.ToByte(key.Substring(2 * k, 2), 16); }
        int e = Err(DeviceIoControl(h, LuksCode, b, 128, b, 128, out r, Z)); Got((cmd == 3 ? "unlock " : "lock ") + e + " state " + BitConverter.ToInt32(b, 16)); if (cmd == 3 && e == 0) try { File.WriteAllBytes(l + ":\\k", new byte[5000]); Got("files " + Directory.GetFileSystemEntries(l + ":\\").Length); } catch (Exception x) { Got("EXCEPTION " + x.Message); } }
    var o = new List<string>(); foreach (var x in seen) o.Add(x.Value + "x " + x.Key); return string.Join(", ", o.ToArray()); }
  const uint LuksCode = 0x221F4C;
  static string Proc(string n) { var o = new StringBuilder(); foreach (var p in Process.GetProcessesByName(n)) { o.Append(p.HandleCount + "," + p.PrivateMemorySize64 + "," + p.Threads.Count + "," + GetGuiResources(p.Handle, 0) + "," + GetGuiResources(p.Handle, 1)); break; } return o.ToString(); }
  public static string Do(string[] a) {
    switch (a[0]) {
      case "snap": return Snap();
      case "perf": return Perf();
      case "repeat": return Repeat(a[1], a[2], int.Parse(a[3]));
      case "luks": return Luks(a[1], a[2], long.Parse(a[3]), int.Parse(a[4]));
      case "proc": return Proc(a[1]);
    } return "unknown command"; }
}
