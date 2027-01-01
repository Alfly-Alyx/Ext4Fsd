# opened from a handle, with an empty or a relative name : ext volume compared with NTFS
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class O { [StructLayout(LayoutKind.Sequential)] struct US { public ushort l, m; public IntPtr b; } [StructLayout(LayoutKind.Sequential)] struct OA { public int l; public IntPtr r, n; public uint a; public IntPtr s, q; } [StructLayout(LayoutKind.Sequential)] struct IO { public IntPtr s, i; }
 [DllImport("ntdll")] static extern uint NtCreateFile(out IntPtr h, uint a, ref OA o, out IO i, IntPtr z, uint f, uint s, uint d, uint c, IntPtr e, int n); [DllImport("ntdll")] static extern int NtClose(IntPtr h);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
 [DllImport("kernel32", SetLastError=true, CharSet=CharSet.Unicode)] static extern uint GetFinalPathNameByHandleW(IntPtr h, System.Text.StringBuilder b, uint n, uint f);
 [DllImport("kernel32", SetLastError=true)] static extern bool SetFileInformationByHandle(IntPtr h, int c, byte[] b, int n);
 // base object, relative name, access, disposition, options; then the name of what was opened, or its deletion
 public static string Rel(string root, string name, uint acc, uint disp, uint opt, bool del) { IntPtr r = CreateFileW(root, 0x80000000, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero); if (r == (IntPtr)(-1)) return "root error " + Marshal.GetLastWin32Error();
  var u = new US { l = (ushort)(name.Length * 2), m = (ushort)(name.Length * 2 + 2), b = Marshal.StringToHGlobalUni(name) }; IntPtr p = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(US))); Marshal.StructureToPtr(u, p, false);
  var o = new OA { l = Marshal.SizeOf(typeof(OA)), r = r, n = p, a = 0x40 }; IO i; IntPtr h; uint s = NtCreateFile(out h, acc | 0x100000, ref o, out i, IntPtr.Zero, 128, 7, disp, opt | 0x20, IntPtr.Zero, 0); string x = s.ToString("x8");
  if (s == 0) { x = "ok " + i.i; if (del) x += " deleted " + SetFileInformationByHandle(h, 4, new byte[] { 1 }, 1); else { var b = new System.Text.StringBuilder(600); if (GetFinalPathNameByHandleW(h, b, 600, 0) > 0) x += " " + b.ToString().Substring(7); } NtClose(h); } NtClose(r); return x; } }
'@
function OSame($name, [scriptblock]$do) { $v = foreach ($r in 'C:', 'X:') { try { "$(& $do $r | select -Last 1)" } catch { "exception $($_.Exception.GetBaseException().Message)" -replace '[CX]:', '' } }
  if ("$($v[0])" -eq "$($v[1])") { Note "PASS relative: $name : $($v[1])" } else { Note "FAIL relative: $name : '$($v[1])' instead of '$($v[0])'" } }
foreach ($r in 'C:', 'X:') { if (Test-Path $r\rel) { cmd /c "rd /s /q $r\rel" }; mkdir $r\rel\d | Out-Null; [IO.File]::WriteAllText("$r\rel\f", 'f'); [IO.File]::WriteAllText("$r\rel\d\g", 'g'); [void][M]::Ln("$r\rel\f2", "$r\rel\f"); [void][M]::Ln("$r\rel\f3", "$r\rel\f"); cmd /c "mklink /d $r\rel\l d" | Out-Null }
OSame 'empty name' { param($r) "$([O]::Rel("$r\", '', 1, 1, 0, $false)), $([O]::Rel("$r\rel\d", '', 1, 1, 0, $false)), $([O]::Rel("$r\rel\f", '', 1, 1, 0, $false)), $([O]::Rel("$r\rel\l", '', 1, 1, 0, $false))" }
OSame 'empty name, directory or not' { param($r) "$([O]::Rel("$r\", '', 1, 1, 1, $false)), $([O]::Rel("$r\rel\d", '', 1, 1, 1, $false)), $([O]::Rel("$r\rel\d", '', 1, 1, 0x40, $false)), $([O]::Rel("$r\rel\f", '', 1, 1, 1, $false)), $([O]::Rel("$r\rel\f", '', 1, 1, 0x40, $false))" }
OSame 'empty name, other dispositions' { param($r) "$([O]::Rel("$r\rel\d", '', 1, 2, 0, $false)), $([O]::Rel("$r\rel\f", '', 1, 2, 0, $false)), $([O]::Rel("$r\rel\f", '', 1, 3, 0, $false)), $([O]::Rel("$r\rel\d", '', 1, 3, 1, $false))" }
OSame 'relative name' { param($r) "$([O]::Rel("$r\", 'rel\f', 1, 1, 0, $false)), $([O]::Rel("$r\rel", 'd\g', 1, 1, 0, $false)), $([O]::Rel("$r\rel\l", 'g', 1, 1, 0, $false)), $([O]::Rel("$r\rel", 'none', 1, 1, 0, $false)), $([O]::Rel("$r\rel", '\f', 1, 1, 0, $false)), $([O]::Rel("$r\rel\d", 'new', 3, 2, 0, $false))" }
OSame 'relative to a file' { param($r) "$([O]::Rel("$r\rel\f", 'x', 1, 1, 0, $false)), $([O]::Rel("$r\rel\f", 'x', 1, 2, 0, $false))" }
OSame 'one name of a file deleted from its handle' { param($r) "$([O]::Rel("$r\rel\f2", '', 0x10000, 1, 0, $true)) $((Get-ChildItem $r\rel -File | sort Name | % Name) -join ',') $([O]::Rel("$r\rel\f", '', 0x10000, 1, 0, $true)) $((Get-ChildItem $r\rel -File | sort Name | % Name) -join ',') $([IO.File]::ReadAllText("$r\rel\f3"))" }
OSame 'from the volume' { param($r) "$([O]::Rel("\\.\$r", '', 1, 1, 0, $false)), $([O]::Rel("\\.\$r", 'rel', 1, 1, 0, $false)), $([O]::Rel("\\.\$r", 'rel\f', 1, 1, 0, $false)), $([O]::Rel("\\.\$r", '\rel', 1, 1, 0, $false))" }
