using System; using System.Collections.Generic; using System.IO; using System.Runtime.InteropServices;
// changes inodes of an ext volume that is locked and dismounted
public class Ext : IDisposable {
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool MoveFileExW(string a, string b, int f);
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool CreateHardLinkW(string a, string b, IntPtr s);
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint c, uint f, IntPtr t);
  public static int Open(string n, uint a, uint f) { using (var h = CreateFileW(n, a, 7, IntPtr.Zero, 3, f, IntPtr.Zero)) return h.IsInvalid ? Marshal.GetLastWin32Error() : 0; }
  public static int Replace(string a, string b) { return MoveFileExW(a, b, 1) ? 0 : Marshal.GetLastWin32Error(); }
  public static int Link(string a, string b) { return CreateHardLinkW(a, b, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error(); }
  Raw r; public int Bs, Is; uint ipg, inodes, seed; int ds; long gd; bool csum; public int Locked;
  static uint U(byte[] b, int o) { return BitConverter.ToUInt32(b, o); } static ushort S(byte[] b, int o) { return BitConverter.ToUInt16(b, o); }
  static void P(byte[] b, int o, uint v) { BitConverter.GetBytes(v).CopyTo(b, o); }
  static uint Crc(uint c, byte[] b, int l) { for (int i = 0; i < l; i++) { c ^= b[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ ((c & 1) * 0x82F63B78u); } return c; }
  public Ext(string v) { r = new Raw(v, true); Locked = r.LockDismount(); byte[] s = r.Read(0, 4096); int q = 1024; if (S(s, q + 56) != 0xEF53) throw new IOException("no ext superblock");
    Bs = 1024 << (int)U(s, q + 24); ipg = U(s, q + 40); inodes = U(s, q); Is = U(s, q + 76) == 0 ? 128 : S(s, q + 88); ds = (U(s, q + 96) & 0x80) != 0 ? S(s, q + 254) : 32; csum = (U(s, q + 100) & 0x400) != 0;
    gd = ((long)U(s, q + 20) + 1) * Bs; byte[] u = new byte[16]; Array.Copy(s, q + 104, u, 0, 16); seed = Crc(0xFFFFFFFF, u, 16); }
  byte[] At(long o, int l) { long a = o & ~4095L; int n = (int)((o + l - a + 4095) & ~4095L); byte[] b = r.Read(a, n), c = new byte[l]; Array.Copy(b, (int)(o - a), c, 0, l); return c; }
  long Where(uint i) { byte[] g = At(gd + (i - 1) / ipg * ds, ds); return (long)U(g, 8) * Bs + (long)((i - 1) % ipg) * Is; }
  public byte[] Get(uint i) { return At(Where(i), Is); }
  public void Set(uint i, byte[] b) { b = (byte[])b.Clone();
    if (csum) { b[124] = b[125] = 0; bool hi = Is > 128 && S(b, 128) >= 4; if (hi) b[130] = b[131] = 0; byte[] g = new byte[4]; Array.Copy(b, 100, g, 0, 4); uint c = Crc(Crc(Crc(seed, BitConverter.GetBytes(i), 4), g, 4), b, Is); BitConverter.GetBytes((ushort)c).CopyTo(b, 124); if (hi) BitConverter.GetBytes((ushort)(c >> 16)).CopyTo(b, 130); }
    long o = Where(i), a = o & ~4095L; byte[] p = r.Read(a, 4096); b.CopyTo(p, (int)(o - a)); r.Put(a, p); }
  public uint Find(uint size) { for (uint i = 11; i <= inodes; i++) { byte[] b = Get(i); if (U(b, 4) == size && S(b, 26) == 1 && (S(b, 0) >> 12) == 8) return i; } return 0; }
  void Walk(uint b, int level, List<uint> l) { if (b == 0) return; if (level == 0) { l.Add(b); return; } byte[] d = At((long)b * Bs, Bs); for (int i = 0; i < Bs; i += 4) Walk(U(d, i), level - 1, l); }
  public List<uint> Bad() { byte[] b = Get(1); var l = new List<uint>(); for (int i = 0; i < 14; i++) Walk(U(b, 40 + i * 4), i < 12 ? 0 : i - 11, l); return l; }
  // gives the blocks of the list of bad blocks to a file, as extents that were never written if the file has extents
  public string Give(uint f) { List<uint> l = Bad(); byte[] b = Get(f), one = Get(1); string t = "";
    if ((U(b, 32) & 0x80000) != 0) { l.Sort(); Array.Clear(b, 40, 60); int n = 0; for (int i = 0; i < l.Count; ) { int j = i; while (j < l.Count && l[j] == l[i] + (j - i)) j++; if (n == 4) throw new IOException("too many parts");
        P(b, 52 + 12 * n, (uint)i); BitConverter.GetBytes((ushort)(j - i + 32768)).CopyTo(b, 56 + 12 * n); P(b, 60 + 12 * n, l[i]); t += " " + l[i] + "+" + (j - i); n++; i = j; }
      BitConverter.GetBytes((ushort)0xF30A).CopyTo(b, 40); b[42] = (byte)n; b[44] = 4; P(b, 28, (uint)(l.Count * (Bs / 512)));
    } else { Array.Copy(one, 40, b, 40, 60); P(b, 28, U(one, 28)); }
    P(b, 4, (uint)(l.Count * Bs)); Set(f, b); Array.Clear(one, 40, 60); P(one, 4, 0); P(one, 28, 0); Set(1, one); return l.Count + " blocks of " + Bs + t; }
  public static byte[] Size(byte[] b, int d) { b = (byte[])b.Clone(); P(b, 4, (uint)(U(b, 4) + d)); return b; }
  public static byte[] Links(byte[] b, int n) { b = (byte[])b.Clone(); b[26] = (byte)n; return b; }
  public void Dispose() { r.Dispose(); }
}
