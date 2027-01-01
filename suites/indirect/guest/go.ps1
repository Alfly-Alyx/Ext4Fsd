. C:\t\note.ps1
trap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }
. C:\t\driver.ps1; Start-Ext2Fsd
Add-Type @'
using System; using System.IO;
public static class Grow {
  static byte V(int n, int k) { return (byte)(n * 31 + k * 7 + 1); }
  // files of 13 to 40 blocks, written block by block, until the volume is full
  public static int Fill(string d, int seed, int minutes) { Random r = new Random(seed); byte[] b = new byte[1024]; int n = 0; DateTime end = DateTime.Now.AddMinutes(minutes);
    for (; DateTime.Now < end; n++) { int l = 13 + r.Next(28); try { using (FileStream f = new FileStream(d + "\\" + n, FileMode.Create, FileAccess.Write, FileShare.Read, 1)) for (int k = 0; k < l; k++) { for (int i = 0; i < 1024; i++) b[i] = V(n, k); f.Write(b, 0, 1024); } } catch (IOException) { File.Delete(d + "\\" + n); break; } } return n; }
  public static int Wrong(string d, int seed, int count) { Random r = new Random(seed); int bad = 0; for (int n = 0; n < count; n++) { int l = 13 + r.Next(28); try { byte[] a = File.ReadAllBytes(d + "\\" + n); bool ok = a.Length == l * 1024; for (int k = 0; ok && k < l; k++) ok = a[k * 1024] == V(n, k) && a[k * 1024 + 1023] == V(n, k); if (!ok) bad++; } catch (IOException) { bad++; } } return bad; } }
'@
foreach ($n in 'I4', 'I2', 'I3') { try { On $n; mkdir X:\f, X:\g | Out-Null
  $c = [Grow]::Fill('X:\g', 1, 12); Note "$n $c files, free $([IO.DriveInfo]::new('X').AvailableFreeSpace)"; check "$n damaged files" ([Grow]::Wrong('X:\g', 1, $c)) 0
  Remove-Item X:\g -Recurse -Force; check "$n files deleted" (Test-Path X:\g) False
  $c = [Grow]::Fill('X:\f', 2, 12); Note "$n $c files, free $([IO.DriveInfo]::new('X').AvailableFreeSpace)"; Off; Start-Sleep 2; On $n; check "$n damaged files after a new start of the disk" ([Grow]::Wrong('X:\f', 2, $c)) 0
  } catch { Note "ERROR $n $_ line $($_.InvocationInfo.ScriptLineNumber)"; $bad++ }
  try { Off } catch { Note "off: $_" } }
Note "failed: $bad"; Note ' FIN'
