using System; using System.Collections.Generic; using System.IO; using System.Linq; using System.Runtime.InteropServices; using System.Text; using Microsoft.Win32.SafeHandles;
public class E {
  [StructLayout(LayoutKind.Sequential)] struct US { public ushort l, m; public IntPtr b; }
  [StructLayout(LayoutKind.Sequential)] struct OA { public int len; public IntPtr root, name; public int attr; public IntPtr sd, qos; }
  [DllImport("ntdll")] static extern int NtCreateFile(out IntPtr h, uint access, ref OA o, IntPtr[] io, IntPtr alloc, int attr, int share, int disp, int opt, byte[] ea, int n);
  [DllImport("ntdll")] static extern int NtSetEaFile(IntPtr h, IntPtr[] io, byte[] b, int n);
  [DllImport("ntdll")] static extern int NtQueryEaFile(IntPtr h, IntPtr[] io, byte[] b, int n, bool one, IntPtr l, int ln, IntPtr i, bool restart);
  [DllImport("ntdll")] static extern int NtClose(IntPtr h);
  public static byte[] Buf(params string[] a) { var m = new MemoryStream(); for (int i = 0; i < a.Length; i += 2) {
      var n = Encoding.ASCII.GetBytes(a[i]); var v = Encoding.ASCII.GetBytes(a[i + 1]); int s = 8 + n.Length + 1 + v.Length, t = i + 2 < a.Length ? (s + 3) & ~3 : s;
      var b = new byte[t]; BitConverter.GetBytes(i + 2 < a.Length ? t : 0).CopyTo(b, 0); b[5] = (byte)n.Length; BitConverter.GetBytes((ushort)v.Length).CopyTo(b, 6); n.CopyTo(b, 8); v.CopyTo(b, 9 + n.Length); m.Write(b, 0, t); }
    return m.ToArray(); }
  // disp: 1 open, 3 open or create, 5 overwrite or create
  static IntPtr Open(string p, int disp, byte[] ea, out int st) { string q = "\\??\\" + p; var u = new US { l = (ushort)(q.Length * 2), m = (ushort)(q.Length * 2), b = Marshal.StringToHGlobalUni(q) };
    IntPtr pu = Marshal.AllocHGlobal(16); Marshal.StructureToPtr(u, pu, false); var o = new OA { len = Marshal.SizeOf(typeof(OA)), name = pu, attr = 0x40 }; IntPtr h;
    st = NtCreateFile(out h, 0x0012019F, ref o, new IntPtr[2], IntPtr.Zero, 0x80, 7, disp, 0x20, ea, ea == null ? 0 : ea.Length); return h; }
  static string X(int s) { return s.ToString("X"); }
  public static string Create(string p, params string[] a) { int s; var h = Open(p, 5, a.Length == 0 ? null : Buf(a), out s); if (s >= 0) NtClose(h); return X(s); }
  public static string Set(string p, params string[] a) { int s; var h = Open(p, 3, null, out s); if (s < 0) return "open " + X(s); var b = Buf(a); s = NtSetEaFile(h, new IntPtr[2], b, b.Length); NtClose(h); return X(s); }
  public static string List(string p) { int s; var h = Open(p, 1, null, out s); if (s < 0) return "open " + X(s); var b = new byte[70000]; s = NtQueryEaFile(h, new IntPtr[2], b, b.Length, false, IntPtr.Zero, 0, IntPtr.Zero, true); NtClose(h);
    if (s != 0) return X(s) == "C0000052" ? "none" : "status " + X(s); var r = new List<string>(); int o = 0;
    while (true) { int nl = b[o + 5], vl = BitConverter.ToUInt16(b, o + 6); string v = Encoding.ASCII.GetString(b, o + 9 + nl, vl); r.Add(Encoding.ASCII.GetString(b, o + 8, nl) + "=" + (vl > 12 ? v[0] + "*" + vl : v)); int n = BitConverter.ToInt32(b, o); if (n == 0) break; o += n; }
    return string.Join(" ", r); }
}
