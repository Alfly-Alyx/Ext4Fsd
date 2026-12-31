# dot-sourced: the whole menu of an item of the Explorer, with the lists inside it, that Verbs() doesn't give
Add-Type @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
[ComImport, Guid("000214E6-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] public interface IFolder { void a(); void b(); void c(); void d(); void e(); void f(); void g(); [PreserveSig] int GetUIObjectOf(IntPtr w, uint n, ref IntPtr p, ref Guid id, IntPtr r, [MarshalAs(UnmanagedType.Interface)] out IMenu o); }
[ComImport, Guid("000214E4-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)] public interface IMenu { [PreserveSig] int QueryContextMenu(IntPtr m, uint i, uint first, uint last, uint flags); [PreserveSig] int InvokeCommand(ref Info i); void GetCommandString(); }
[StructLayout(LayoutKind.Sequential)] public struct Info { public int size, mask; public IntPtr window, verb, args, dir; public int show, hotkey; public IntPtr icon; }
public static class M {
  [DllImport("shell32", CharSet=CharSet.Unicode)] static extern int SHParseDisplayName(string n, IntPtr c, out IntPtr p, uint a, out uint b);
  [DllImport("shell32")] static extern int SHBindToParent(IntPtr p, ref Guid id, [MarshalAs(UnmanagedType.Interface)] out IFolder f, out IntPtr last);
  [DllImport("user32")] static extern IntPtr CreatePopupMenu(); [DllImport("user32")] static extern bool DestroyMenu(IntPtr m); [DllImport("user32")] static extern int GetMenuItemCount(IntPtr m); [DllImport("user32")] static extern IntPtr GetSubMenu(IntPtr m, int i); [DllImport("user32")] static extern uint GetMenuItemID(IntPtr m, int i);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetMenuStringW(IntPtr m, uint i, StringBuilder s, int n, uint f);
  static string Text(IntPtr m, string list, List<KeyValuePair<string, uint>> ids) { var r = new List<string>(); for (int i = 0; i < GetMenuItemCount(m); i++) { var b = new StringBuilder(300); GetMenuStringW(m, (uint)i, b, 300, 0x400); var s = b.ToString().Replace("&", ""); var u = GetSubMenu(m, i); if (u != IntPtr.Zero) s += " > [" + Text(u, s + " > ", ids) + "]"; else if (s != "") ids.Add(new KeyValuePair<string, uint>(list + s, GetMenuItemID(m, i))); if (s != "") r.Add(s); } return string.Join(" / ", r.ToArray()); }
  static string Do(string name, string start, string with) { IntPtr p, last; uint x; int e = SHParseDisplayName(name, IntPtr.Zero, out p, 0, out x); if (e != 0) return "parse " + e.ToString("x"); var f = new Guid("000214E6-0000-0000-C000-000000000046"); IFolder folder; e = SHBindToParent(p, ref f, out folder, out last); if (e != 0) return "bind " + e.ToString("x");
    var g = new Guid("000214E4-0000-0000-C000-000000000046"); IMenu menu; e = folder.GetUIObjectOf(IntPtr.Zero, 1, ref last, ref g, IntPtr.Zero, out menu); if (e != 0) return "menu " + e.ToString("x"); var m = CreatePopupMenu(); try { e = menu.QueryContextMenu(m, 0, 1, 0x7fff, 0); var ids = new List<KeyValuePair<string, uint>>(); var t = Text(m, "", ids); if (start == null) return t;
      foreach (var k in ids) if (k.Key.StartsWith(start) && k.Key.Contains(with) && !k.Key.Contains("> Lock")) { var i = new Info(); i.size = Marshal.SizeOf(typeof(Info)); i.verb = (IntPtr)(k.Value - 1); i.show = 1; return k.Key + " : " + menu.InvokeCommand(ref i).ToString("x"); } return "no entry " + start; } finally { DestroyMenu(m); } }
  public static string List(string name) { return Do(name, null, ""); }
  // chooses the first entry that begins with this text, also inside a list
  public static string Choose(string name, string start) { return Do(name, start, ""); }
  // the same, and that contains this other text, such as "(disk 2,"
  public static string Choose(string name, string start, string with) { return Do(name, start, with); }
}
'@
