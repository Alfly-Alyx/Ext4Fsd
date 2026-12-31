# long symlinks: the path is in a block, which is reused at once by the next link
$a = 'A' * 90; $b = 'B' * 80
mkdir "X:\long\$a\$a", "X:\long\$b", X:\long\k | Out-Null
[IO.File]::WriteAllText("X:\long\$a\$a\t.txt", 'target A'); [IO.File]::WriteAllText("X:\long\$b\t.txt", 'target B')
$pa = "$a\$a\t.txt"; $pb = "$b\t.txt"
function Mk($l, $p) { cmd /c "mklink $l $p" | Out-Null }
function See($l) { "$([V]::Read($l) -replace 'A{90}', 'a' -replace 'B{80}', 'b') $(try { Txt $l } catch { 'unreadable' })" }
$wa = 'a\a\t.txt target A'; $wb = 'b\t.txt target B'
$bad = 0; foreach ($i in 1..30) { foreach ($n in 'same', "other$i") {
  Mk X:\long\l $pa; $x = See X:\long\l; $d = [V]::Del('X:\long\l'); $l = if ($n -eq 'same') { 'X:\long\l' } else { "X:\long\$n" }; Mk $l $pb; $y = See $l
  if ($x -ne $wa -or $d -ne 'ok' -or $y -ne $wb) { $bad++; if ($bad -lt 4) { Note "long $i $n : '$x' $d '$y'" } }; [V]::Del($l) | Out-Null
  Mk X:\long\l $pb; $x = See X:\long\l; [V]::Del('X:\long\l') | Out-Null; Mk $l $pa; $y = See $l; if ($x -ne $wb -or $y -ne $wa) { $bad++; if ($bad -lt 4) { Note "long back $i $n : '$x' '$y'" } }; [V]::Del($l) | Out-Null } }
Ck 'long links read after the block was reused, 120 times' { $bad } 0
# kept for the reading after the remount and in Linux
foreach ($i in 1..8) { Mk "X:\long\old$i" $pa }; foreach ($i in 1..8) { See "X:\long\old$i" | Out-Null; [V]::Del("X:\long\old$i") | Out-Null; Mk "X:\long\k\n$i" $pb.Insert(0, '..\'); }
[IO.File]::WriteAllText('X:\long\data.txt', 'D' * 4096); [IO.File]::Delete('X:\long\data.txt'); foreach ($i in 9..12) { Mk "X:\long\k\n$i" $pb.Insert(0, '..\') }
function Kept { (@(foreach ($i in 1..12) { See "X:\long\k\n$i" }) | select -Unique) -join ' | ' }
Ck 'kept long links before the remount' { Kept } '..\b\t.txt target B'
# 59 characters are stored in the inode, 60 and more in a block
$len = 58, 59, 60, 61, 200; foreach ($i in $len) { Mk "X:\long\k\s$i" ('C' * $i) }
function Sizes { (@(foreach ($i in $len) { $r = [V]::Read("X:\long\k\s$i"); if ($r -eq 'C' * $i) { $i } else { "$i bad" } })) -join ' ' }
Ck 'links of 58 to 200 characters before the remount' { Sizes } '58 59 60 61 200'
Note "remount: $([V]::Go())"; Start-Sleep 3
Ck 'kept long links after the remount' { Kept } '..\b\t.txt target B'
Ck 'links of 58 to 200 characters after the remount' { Sizes } '58 59 60 61 200'
