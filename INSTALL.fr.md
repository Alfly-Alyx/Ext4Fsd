# Installer le pilote à la main

[English](INSTALL.md)

Il n'y a pas de programme d'installation. Ces étapes mettent les fichiers en place et les déclarent à Windows. Elles valent pour Windows 10 et 11 en 64 bits, sur processeur Intel ou AMD (x64).

## Ce qu'il faut

Un pilote que vous compilez vous-même n'est pas signé par Microsoft. Windows ne le charge qu'en mode de signature de test : désactivez le démarrage sécurisé (Secure Boot) dans le micrologiciel, lancez `bcdedit /set testsigning on` en administrateur, puis redémarrez. Cela réduit la protection de l'ordinateur : une machine virtuelle est préférable.

Mettez ces fichiers dans un nouveau dossier `C:\Program Files\Ext2Fsd`. Les projets d'`Ext4Fsd.sln` les écrivent dans leur dossier `Release\x64`, et le pilote dans `drivers\Release\x64`.

| Fichier | Compilé par | Rôle |
|---|---|---|
| `Ext2Fsd.sys` | `Ext4Fsd` | le pilote |
| `Ext2Fsd.inf` | dans `Ext4Fsd`, sans compilation | déclare le pilote |
| `Ext2Srv.exe` | `Ext2Srv` | service qui attribue les lettres de lecteur |
| `Ext2Mgr.exe` | `Ext2Mgr` | affiche les disques et change les réglages |
| `Ext2Defrag.exe` | `Ext2Defrag` | défragmente les disques durs et envoie le TRIM aux SSD |
| `uext.dll` | `Ext2Fmt` | permet à `format` et `chkdsk` de Windows de traiter ext2, ext3 et ext4 |
| `e2fsck.exe` | `Ext2Fsck/build.sh` | vérifie et répare les volumes |
| `resize2fs.exe` | `Ext2Fsck/build.sh` | agrandit ou rétrécit les volumes, pour `Ext2Mgr.exe` et, avec `Ext2Srv.exe`, pour la Gestion des disques et diskpart |
| `e2fsck-licenses.txt` | `Ext2Fsck/licenses.txt`, renommé | licences de `e2fsck.exe` et de `resize2fs.exe` et adresse de leur code source, à garder avec les programmes |
| `extkey.dll` | `Ext2Key` | ajoute Déverrouiller et Verrouiller au clic droit |

`Ext2Srv.exe` et `Ext2Mgr.exe` ont aussi besoin du [Visual C++ Redistributable pour x64](https://aka.ms/vs/17/release/vc_redist.x64.exe) de Microsoft. Installez-le d'abord.

Lancez toutes les commandes ci-dessous dans une invite de commandes ouverte en administrateur, pas dans PowerShell.

## Installation

### 1. Le pilote

```bat
cd /d "%ProgramFiles%\Ext2Fsd"
start /wait rundll32 setupapi.dll,InstallHinfSection DefaultInstall 132 %ProgramFiles%\Ext2Fsd\Ext2Fsd.inf
net start Ext2Fsd
```

### 2. Les lettres de lecteur

Le service donne une lettre aux volumes ext2, ext3 et ext4 au démarrage de Windows et au branchement d'un disque.

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Srv.exe" /installasservice
net start Ext2Srv
```

### 3. Formatage et vérification

Pour `format X: /fs:ext4 /q`, `chkdsk X:` et `chkdsk X: /f` :

```bat
copy /y uext.dll %SystemRoot%\System32\uext2.dll
copy /y uext.dll %SystemRoot%\System32\uext3.dll
copy /y uext.dll %SystemRoot%\System32\uext4.dll
copy /y e2fsck.exe %SystemRoot%\System32
copy /y resize2fs.exe %SystemRoot%\System32
if not exist %SystemRoot%\System32\uraw.dll copy uext.dll %SystemRoot%\System32\uraw.dll
```

`chkdsk` charge `uraw.dll` pour les volumes que Windows ne connaît pas. S'il y en a déjà un, il appartient à un autre programme, comme VolFormat, et il reste en place.

### 4. L'optimisation automatique

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Defrag.exe" /install
```

Cette commande fait deux choses :

- Elle crée la tâche `Ext2Fsd\Optimize` dans le Planificateur de tâches. Pendant la maintenance automatique de Windows, en général une fois par semaine, cette tâche défragmente les volumes ext3 et ext4 des disques durs et envoie le TRIM à ceux des SSD. Elle suit la fréquence de la tâche que Windows a pour NTFS, et ne fait rien si celle-ci est désactivée. Les volumes sans journal, comme ext2, sont ignorés.
- Elle écrit les valeurs `Optimize...` et `Signatures` dans `HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4`, pour qu'une commande `defrag` de VolFormat puisse lancer ce programme. Sans VolFormat, elles n'ont aucun effet.

Pour optimiser un volume vous-même, lancez `Ext2Defrag.exe X:`. Pour qu'un volume soit ignoré par la tâche, lancez `Ext2Defrag.exe X: /exclude`. Sans option, le programme affiche toutes les autres.

### 5. Les entrées du clic droit (facultatif)

```bat
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /ve /d "Vérifier et réparer (ext2, ext3, ext4)..." /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /v Icon /d "%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check\command" /ve /d "\"%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe\" /check %1" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /ve /d "Changer la taille (ext2, ext3, ext4)..." /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /v Icon /d "%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe" /f
reg add "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize\command" /ve /d "\"%ProgramFiles%\Ext2Fsd\Ext2Mgr.exe\" /resize %1" /f
```

### 6. Les entrées Déverrouiller et Verrouiller (facultatif)

Elles ouvrent et referment, avec leur mot de passe, les dossiers chiffrés d'un volume ext4 et les volumes chiffrés avec LUKS. Cette commande inscrit `extkey.dll`, qui doit rester dans ce dossier :

```bat
regsvr32 "%ProgramFiles%\Ext2Fsd\extkey.dll"
```

Les entrées sont dans le clic droit des lecteurs qui ont des dossiers chiffrés. Pour un volume LUKS, « Déverrouiller avec ExtFS » est dans le clic droit de « Ce PC », et dans celui du lecteur si le volume a une lettre. Sous Windows 11, choisissez d'abord « Afficher plus d'options ». Le mot de passe n'est enregistré nulle part.

### 7. VolFormat (facultatif)

[VolFormat](https://github.com/Alfly-Alyx/VolFormat/releases) est un programme séparé qui formate les lecteurs depuis le clic droit. Installez-le, puis ajoutez ext2, ext3 et ext4 à sa liste, et aux systèmes de fichiers que son `uraw.dll` sait vérifier :

```bat
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v Library /d "%SystemRoot%\System32\uext4.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext4" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v Library /d "%SystemRoot%\System32\uext3.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext3" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v Library /d "%SystemRoot%\System32\uext2.dll" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v BlockSizes /d "1024 2048 4096" /f
reg add "HKLM\Software\VolFormat\FileSystems\ext2" /v LabelMax /t REG_DWORD /d 16 /f
reg add "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /v Library /d "%SystemRoot%\System32\uext4.dll" /f
reg add "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /v Signatures /d "1080:53EF+1100:00000000 1080:53EF+1100:01000000" /f
```

## Mise à jour

Fermez Ext2Mgr. Ces commandes arrêtent le service et effacent `uraw.dll` si elle vient de ce pilote, pour que l'étape 3 installe la nouvelle :

```bat
net stop Ext2Srv
fc /b %SystemRoot%\System32\uraw.dll %SystemRoot%\System32\uext4.dll >nul && del %SystemRoot%\System32\uraw.dll
```

Si vous avez fait l'étape 6, l'Explorateur peut garder `extkey.dll` ouverte. Renommez l'ancienne, et supprimez-la après le redémarrage de Windows :

```bat
ren "%ProgramFiles%\Ext2Fsd\extkey.dll" extkey.old
```

Copiez ensuite les nouveaux fichiers à la place des anciens, refaites les étapes 1 à 4, et la 6 si vous l'aviez faite, puis redémarrez Windows. L'ancien pilote reste chargé jusque-là.

## Désinstallation

Fermez Ext2Mgr. `reg delete` et `regsvr32` affichent une erreur pour les étapes facultatives que vous n'avez pas faites, c'est normal.

```bat
"%ProgramFiles%\Ext2Fsd\Ext2Defrag.exe" /uninstall
net stop Ext2Srv
"%ProgramFiles%\Ext2Fsd\Ext2Srv.exe" /removeservice
start /wait rundll32 setupapi.dll,InstallHinfSection DefaultUninstall 132 %ProgramFiles%\Ext2Fsd\Ext2Fsd.inf
reg delete "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Check" /f
reg delete "HKLM\Software\Classes\Drive\shell\Ext2Fsd.Resize" /f
regsvr32 /u "%ProgramFiles%\Ext2Fsd\extkey.dll"
reg delete "HKLM\Software\VolFormat\FileSystems\ext4" /f
reg delete "HKLM\Software\VolFormat\FileSystems\ext3" /f
reg delete "HKLM\Software\VolFormat\FileSystems\ext2" /f
reg delete "HKLM\Software\VolFormat\Checkers\ext2/ext3/ext4" /f
fc /b %SystemRoot%\System32\uraw.dll %SystemRoot%\System32\uext4.dll >nul && del %SystemRoot%\System32\uraw.dll
del %SystemRoot%\System32\uext2.dll %SystemRoot%\System32\uext3.dll %SystemRoot%\System32\uext4.dll %SystemRoot%\System32\e2fsck.exe %SystemRoot%\System32\resize2fs.exe
```

Redémarrez ensuite Windows et supprimez le dossier `C:\Program Files\Ext2Fsd`. Windows ne retire un pilote chargé qu'au redémarrage : ne le réinstallez pas avant. VolFormat a sa propre entrée dans la liste des applications installées.

Si vous avez activé le mode de signature de test seulement pour ce pilote, désactivez-le avec `bcdedit /set testsigning off`.
