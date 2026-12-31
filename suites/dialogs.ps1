# dot-sourced by go.ps1 : the windows opened by the installer, also when they are behind other windows
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Dlg { delegate bool EP(IntPtr h, IntPtr l); [DllImport("user32")] static extern bool EnumWindows(EP f, IntPtr l); [DllImport("user32")] static extern bool EnumChildWindows(IntPtr p, EP f, IntPtr l);
 [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder b, int n); [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder b, int n);
 [DllImport("user32")] static extern int GetWindowThreadProcessId(IntPtr h, out int p); [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h); [DllImport("user32")] static extern IntPtr GetForegroundWindow();
 [DllImport("user32")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
 static string T(IntPtr h) { var b = new StringBuilder(200); GetWindowTextW(h, b, 200); return b.ToString().Replace("\r", " ").Replace("\n", " "); }
 // the control of a window of a process with this text
 public static IntPtr Child(int pid, string text) { IntPtr r = IntPtr.Zero; EnumWindows((h, l) => { int p; GetWindowThreadProcessId(h, out p); if (p == pid) EnumChildWindows(h, (k, m) => { if (T(k).Replace("&", "") == text) r = k; return true; }, IntPtr.Zero); return true; }, IntPtr.Zero); return r; }
 // the visible dialogs : handle, process, in front or behind, texts
 public static List<object[]> All() { var r = new List<object[]>(); EnumWindows((h, l) => { var c = new StringBuilder(50); GetClassNameW(h, c, 50); if (c.ToString() == "#32770" && IsWindowVisible(h)) { int p; GetWindowThreadProcessId(h, out p);
   string t = T(h); EnumChildWindows(h, (k, m) => { string x = T(k); if (x != "") t += " / " + x; return true; }, IntPtr.Zero); r.Add(new object[] { h, p, h == GetForegroundWindow() ? "in front" : "BEHIND", t }); } return true; }, IntPtr.Zero); return r; } }
'@
# answers OK to the messages of Ext2Srv and "later" to the question of Windows about a restart, also when they are behind other windows
$seen = @{}; $srv = 0
function Answer { foreach ($w in [Dlg]::All()) { $n = (Get-Process -Id $w[1] -EA 0).ProcessName
  if ($n -in 'Ext2Srv', 'rundll32') { $t = "window of $n, $($w[2]) : $($w[3])"; if (!$seen["$($w[0])"]) { $seen["$($w[0])"] = 1; if ($n -eq 'Ext2Srv') { $script:srv++ }; Note $t }; [void][Dlg]::PostMessageW($w[0], 0x10, 0, 0) } } }
