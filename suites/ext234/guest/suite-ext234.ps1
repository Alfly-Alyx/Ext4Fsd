
# ---- Suite pour ext2/ext3/ext4 (index des grands dossiers, casse, plus de 16 Tio) ----
# Fonctions a appeler sur un volume deja monte sous la lettre X:. $T est le dossier qui contient noms-lin.txt et noms-win.txt.
Add-Type -TypeDefinition @'
using System; using System.IO; using System.Text; using System.Collections.Generic;
public static class E {
  static string Maj(string s) { var c = s.ToCharArray(); for (int i = 0; i < c.Length; i++) if (c[i] >= 'a' && c[i] <= 'z') c[i] = (char)(c[i] - 32); return new string(c); }
  static string Bilan(string q, int ok, int nb, string ex, DateTime t) { return q + " : " + ok + "/" + nb + " en " + (int)(DateTime.Now - t).TotalMilliseconds + " ms" + (ex != null ? " ; premier echec : " + ex : ""); }
  delegate void Acte(string n);
  static string Pour(string q, string[] noms, int de, int a, Acte f) { int ok = 0; string ex = null; var t = DateTime.Now;
    for (int i = de; i < a; i++) try { f(noms[i]); ok++; } catch (Exception e) { if (ex == null) ex = noms[i] + " : " + e.Message; } return Bilan(q, ok, a - de, ex, t); }
  public static string Lister(string d, string[] attendus) { var t = DateTime.Now; int n = 0; var vus = new HashSet<string>(StringComparer.Ordinal); foreach (var f in Directory.GetFiles(d)) { n++; vus.Add(Path.GetFileName(f)); }
    int ok = 0; string ex = null; foreach (var x in attendus) if (vus.Contains(x)) ok++; else if (ex == null) ex = x; return Bilan("liste (" + n + " entrees, " + vus.Count + " differentes), noms attendus", ok, attendus.Length, ex, t); }
  public static string Ouvrir(string d, string[] n) { return Pour("ouverture", n, 0, n.Length, x => { File.ReadAllBytes(d + "\\" + x); }); }
  public static string Creer(string d, string[] n) { return Pour("creation", n, 0, n.Length, x => { File.WriteAllBytes(d + "\\" + x, Encoding.UTF8.GetBytes(x)); }); }
  public static string Relire(string d, string[] n) { return Pour("relecture", n, 0, n.Length, x => { if (Encoding.UTF8.GetString(File.ReadAllBytes(d + "\\" + x)) != x) throw new Exception("contenu faux"); }); }
  public static string SupprimerMaj(string d, string[] n, int de, int a) { return Pour("suppression avec le nom en majuscules", n, de, a, x => { File.Delete(d + "\\" + Maj(x)); if (File.Exists(d + "\\" + x)) throw new Exception("toujours present"); }); }
  public static string RenommerMaj(string d, string[] n, int de, int a) { return Pour("renommage avec le nom en majuscules", n, de, a, x => { File.Move(d + "\\" + Maj(x), d + "\\ren_" + x); if (File.Exists(d + "\\" + x)) throw new Exception("ancien nom toujours present"); }); }
  // Creation repetee dans des dossiers neufs, pour les echecs rares
  public static string Creations(string r, int dossiers, int nb) { int ok = 0, ko = 0; string ex = null; var t = DateTime.Now;
    for (int d = 0; d < dossiers; d++) { string p = r + "\\c" + d; Directory.CreateDirectory(p); for (int i = 0; i < nb; i++) { string n = p + "\\f_" + (i * 7919 % 100003) + "_nom_assez_long_pour_remplir"; try { File.WriteAllBytes(n, Encoding.UTF8.GetBytes(n)); ok++; } catch (Exception e) { ko++; if (ex == null) ex = n + " : " + e.Message; } } }
    return Bilan("creations dans " + dossiers + " dossiers, echecs " + ko, ok, dossiers * nb, ex, t); }
  // Volume de plus de 16 Tio
  public static string Grand(string r) { int ok = 0; string ex = null; var t = DateTime.Now; for (int i = 1; i <= 300; i++) try { if (File.ReadAllText(r + "\\d" + i + "\\f") != "contenu " + i + "\n") throw new Exception("contenu faux"); ok++; } catch (Exception e) { if (ex == null) ex = "d" + i + " : " + e.Message; } return Bilan("petits fichiers lus juste", ok, 300, ex, t); }
  public static string Haut(string r, string d, bool frag) { string f = r + "\\" + d + (frag ? "\\hfrag" : "\\hplain"); int n = frag ? 1000 : 700, pas = frag ? 2 : 1, ok = 0; string ex = null; var t = DateTime.Now;
    try { var b = File.ReadAllBytes(f); for (int i = 0; i < n; i++) { var a = new byte[4096]; for (int k = 0; k < 4096; k++) a[k] = (byte)i; var s = Encoding.ASCII.GetBytes("/" + d + " " + (frag ? 0 : 1) + " " + i + "\0"); Array.Copy(s, a, s.Length);
        bool bon = true; long o = (long)i * pas * 4096; for (int k = 0; bon && k < 4096; k++) bon = b[o + k] == a[k]; if (frag && i + 1 < n) for (int k = 0; bon && k < 4096; k++) bon = b[o + 4096 + k] == 0; if (bon) ok++; else if (ex == null) ex = "bloc " + i; } } catch (Exception e) { ex = e.Message; } return Bilan(f + " blocs justes", ok, n, ex, t); }
  public static string Refus(string f) { try { File.WriteAllText(f, "x"); return "ecriture ACCEPTEE : " + f; } catch (Exception e) { return "ecriture refusee : " + f + " : " + e.Message; } }
}
'@
$hauts = ([IO.File]::ReadAllText("$T\bigdirs.txt")).Trim().Split(" ")
$lin = [IO.File]::ReadAllLines("$T\noms-lin.txt"); $win = [IO.File]::ReadAllLines("$T\noms-win.txt")
function Essai-Dossier {   # disques ext2, ext3, ext4-casefold
    $d = 'X:\dir'
    Note ([E]::Lister($d, $lin)); Note ([E]::Ouvrir($d, $lin))
    Note ([E]::Creer($d, $win)); Note ([E]::Relire($d, $win))
    Note ([E]::SupprimerMaj($d, $lin, 0, 300)); Note ([E]::RenommerMaj($d, $lin, 300, 400))
    Note "a la fin, 3200 entrees attendues"; Note ([E]::Lister($d, $win))
}
function Essai-Creations { foreach ($i in 1..6) { New-Item -ItemType Directory "X:\s$i" | Out-Null; Note ([E]::Creations("X:\s$i", 5, 1500)) } }
function Essai-Grand([switch]$Ecrire) {   # disque ext234-18tio ; -Ecrire seulement avec le driver ext234
    Note ([E]::Grand('X:')); foreach ($d in $hauts) { Note ([E]::Haut('X:', $d, $true)); Note ([E]::Haut('X:', $d, $false)) }
    if ($Ecrire) { Note ([E]::Refus('X:\nouveau.txt')); Note ([E]::Refus("X:\$($hauts[0])\hplain")); Note ([E]::Haut('X:', $hauts[0], $false)) }
}
