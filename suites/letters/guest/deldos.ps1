param($l)
Add-Type -Name D -Namespace K -MemberDefinition '[DllImport("kernel32.dll", CharSet=CharSet.Ansi)] public static extern bool DefineDosDeviceA(uint f, string n, string t);'
$null = [K.D]::DefineDosDeviceA(2, "${l}:", $null)
