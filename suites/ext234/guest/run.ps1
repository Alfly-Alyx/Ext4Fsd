Add-Type -TypeDefinition @'
using System; using System.IO;
public static class R {
  public static string Read(string f) { var t = DateTime.Now; long n = 0, bad = 0, first = -1; var b = new byte[1 << 16]; using (var s = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.Read, 1)) { int k; while ((k = s.Read(b, 0, b.Length)) > 0) for (int o = 0; o < k; o += 4096) { long v = BitConverter.ToInt64(b, o); if (v != n + 1) { bad++; if (first < 0) first = n; } n++; } }
    return f + " : " + n + " blocks read, " + bad + " wrong, first wrong block " + first + ", " + (int)(DateTime.Now - t).TotalMilliseconds + " ms"; }
  // blocks 0, 2, 4... contain their number, the others are holes
  public static string Sparse(string f) { var b = File.ReadAllBytes(f); int n = b.Length / 4096, bad = 0, first = -1; for (int i = 0; i < n; i++) { long v = BitConverter.ToInt64(b, i * 4096); if (v != (i % 2 == 0 ? i + 1 : 0)) { bad++; if (first < 0) first = i; } } return f + " : " + n + " blocks read, " + bad + " wrong, first wrong block " + first; }
  // rewrites the 128 KiB around the point where 4 GiB are left in the file
  public static string Rewrite(string f) { using (var s = new FileStream(f, FileMode.Open, FileAccess.ReadWrite, FileShare.Read, 1)) { long len = s.Length, a = (len - (1L << 32)) / 65536 * 65536 - 65536 * 8, n = 0; s.Position = a; var b = new byte[1 << 16];
      for (int i = 0; i < 64; i++) { for (int o = 0; o < b.Length; o += 4096) { for (int k = 8; k < 4096; k++) b[o + k] = 0xA5; Array.Copy(BitConverter.GetBytes((a + (long)i * 65536 + o) / 4096 + 1 + (1L << 40)), 0, b, o, 8); n++; } s.Write(b, 0, b.Length); } s.Flush(true); return "rewrote " + n + " blocks from block " + a / 4096; } }
}
'@
Note ([R]::Read('X:\small.bin')); Note ([R]::Sparse('X:\sparse.bin')); Note ([R]::Read('X:\run.bin')); Note ([R]::Rewrite('X:\run.bin'))
