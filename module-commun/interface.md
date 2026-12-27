# Module chkdsk commun, intégré à VolFormat : dossier de reprise

But : que `chkdsk X:` de Windows vérifie et répare aussi les disques XFS, APFS, FATX, ReiserFS, ext2/3/4, etc. VolFormat installe **un seul** `uraw.dll`, qui reconnaît le système de fichiers et appelle la DLL du bon driver. Aucun fichier de Windows n'est remplacé.

**Dossier pas encore définitif** : un essai avec le vrai `chkdsk` est en attente, voir la fin du premier tableau.

Rien n'est encore codé. La partie 1 décrit ce qui a été constaté. Les parties 2 à 6 sont une proposition.

## 1. Ce que fait chkdsk

L'interface n'est pas documentée par Microsoft. Constats faits sous Windows Server 2022 x64 ; Windows 10, 11, ARM64 et 32 bits n'ont pas été essayés.

| Constat | Source |
|---|---|
| Un système de fichiers qui n'est pas de Microsoft est vu comme `RAW`, même quand un driver monte le volume et donne un autre nom. `chkdsk` charge `System32\uraw.dll` et appelle `ChkdskEx`. | essais de la PR 120, [run 52103827414](https://github.com/Alfly-Alyx/Ext4Fsd/actions/runs/52103827414) |
| Avec `uext.dll` installée sous le nom `uraw.dll` : volume ext abîmé, `chkdsk X:` rend 3, `chkdsk X: /f` rend 1, puis `chkdsk X:` rend 0. Essayé avec le driver. | même run |
| Windows n'a pas de `uraw.dll` d'origine. | [run 52122916470](https://github.com/Alfly-Alyx/Ext4Fsd/actions/runs/52122916470) |
| Sans `uraw.dll` : « CHKDSK is not available for RAW drives ». | rapporté par un autre driver, à confirmer par notre essai |
| `Flags` : `/v` = 0x1, `/r` = 0x6, `/x` = 0x100. | code d'Ext4Fsd (`uext.c`), relevé avec un volume FAT32 |
| Le volume est donné sous la forme `\??\X:`. Sans `/f`, ce peut être une copie instantanée (`HarddiskVolumeShadowCopyN`). | constaté pendant la mise au point de la PR 120 |

**Vérification en attente** ([run 52123959565](https://github.com/Alfly-Alyx/Ext4Fsd/actions/runs/52123959565), en file) : valeur de `Fix` et de `Flags` pour chaque option, effet de la valeur de retour, `uxfs.dll` seule, `uraw.dll` dans le dossier courant ou `PATH`, `chkdsk` 32 bits, NTFS, FAT32 et exFAT avec `uraw.dll` présent. Ce dossier sera complété avec le résultat.

### Signature de ChkdskEx

```c
typedef struct { PVOID Table, Reserved; PWSTR String; } DSTRING;      /* objet C++ de ulib.dll : ne lire que String */
typedef struct { UCHAR Major, Minor; ULONG Flags; } CHKDSK_OPTIONS;   /* début de la structure, la suite est inconnue */

BOOL WINAPI ChkdskEx(DSTRING *Volume, PVOID Message, BOOLEAN Fix,
                     CHKDSK_OPTIONS *Options, PULONG ExitStatus);
```

| Argument | |
|---|---|
| `Volume->String` | chemin NT, à ouvrir avec `NtCreateFile`. Pour `CreateFile`, remplacer `\??\` par `\\.\`, et mettre `\\.\GLOBALROOT` devant `\Device\...`. Ce n'est pas toujours une lettre. |
| `Message` | objet C++ interne. Ne pas s'en servir ; écrire le texte sur `STD_OUTPUT_HANDLE`. |
| `Fix` | `/f`. Seul l'octet de poids faible est valable : le déclarer `BOOLEAN`, pas `BOOL`. |
| `Options->Flags` | voir le tableau des options ci-dessus |
| `*ExitStatus` et retour | voir « Codes de retour », partie 2 |

## 2. Inscription d'un driver

    HKEY_LOCAL_MACHINE\SOFTWARE\VolFormat\Checkers\<nom>

Une clé séparée de `FileSystems` est nécessaire : `ReadFileSystems` (src/VolFormat.c, versions 1.0 et 1.0.1) met **toute** sous-clé de `FileSystems` dans la liste de formatage, même sans `Library`. Un driver qui sait vérifier mais pas formater y apparaîtrait à tort.

| Valeur | Type | |
|---|---|---|
| `Library` | `REG_SZ` ou `REG_EXPAND_SZ` | chemin complet de la DLL qui exporte `ChkdskEx`, avec la lettre du disque |
| `Signatures` | `REG_SZ` | comment reconnaître le disque, voir partie 3 |
| `Optimize...` | | noms réservés pour defrag, voir partie 6 |

- `<nom>` : 31 caractères au plus, affiché à l'utilisateur. Une clé par DLL suffit (`ext2/ext3/ext4`, par exemple).
- Ignorer les valeurs inconnues. Lire les vues 64 et 32 bits du registre, comme pour `FileSystems`. Chemin tel que le voit un programme 64 bits : `C:\Windows\System32`, pas `sysnative`.
- La DLL peut être la même que `U<nom>.dll`, utilisée par `format X: /fs:<nom>`.

### Codes de retour, communs à tous les drivers

| Situation | `*ExitStatus` | Retour | `SetLastError` |
|---|---|---|---|
| sain | 0 | `TRUE` | 0 |
| erreurs trouvées et toutes corrigées | 1 | `TRUE` | 0 |
| seulement des défauts sans gravité, laissés en place | 2 | `TRUE` | 0 |
| vérification terminée, erreurs restantes (sans `/f`, ou non réparables) | 3 | `TRUE` | 0 |
| vérification impossible ou interrompue (volume occupé, lecture impossible, outil absent) | 3 | `FALSE` | code Win32 |
| **pas mon système de fichiers**, rien d'écrit | 3 | `FALSE` | `ERROR_UNRECOGNIZED_VOLUME` (1005) |

Ce sont les codes de sortie documentés de `chkdsk` (0 à 3). État actuel : `uext.dll` suit ce tableau et n'utilise pas 2. Une DLL qui rend `FALSE` dès que le code vaut 3 est à corriger pour le cas « erreurs restantes ». L'effet exact de `FALSE` sur le code de sortie de `chkdsk` est en cours d'essai.

### Ce que la DLL du driver doit respecter

1. Refaire sa propre vérification du superbloc. Si ce n'est pas son système de fichiers : **ne rien écrire**, `*ExitStatus = 3`, `SetLastError(ERROR_UNRECOGNIZED_VOLUME)`, retour `FALSE`.
2. Sans `Fix`, ouvrir le volume en lecture seule et ne rien écrire, pas même rejouer le journal.
3. Le verrouillage revient à la DLL du driver (ou à l'outil qu'elle lance), jamais à `uraw.dll`. Avec `Fix`, verrouiller le volume (`FSCTL_LOCK_VOLUME`) avant d'écrire. S'il est occupé : ne rien écrire et rendre 3, sauf si `/x` est demandé (`Flags & 0x100`), qui autorise `FSCTL_DISMOUNT_VOLUME`. Démonter puis rouvrir après la réparation, pour que Windows ne garde pas l'ancien contenu en mémoire.
4. Ne jamais chercher seule une copie de secours du superbloc : un disque reformaté dans un autre système peut en contenir une vieille. C'est à réserver à l'outil en ligne de commande du driver.
5. Lire et écrire par multiples de 4096 octets, alignés, pour les disques à secteurs de 4 Kio.
6. Options, même règle pour tous les drivers :

   | Option | Règle proposée |
   |---|---|
   | aucune | lecture seule |
   | `/f` | réparer, seulement si le volume peut être verrouillé |
   | `/x` | comme `/f`, avec démontage forcé si le volume est occupé. Un driver peut le refuser : il n'écrit rien, le dit, et rend 3 et `FALSE`. |
   | `/r`, `/b` | comme `/f` ; dire que la recherche de secteurs défectueux n'est pas faite, si c'est le cas |
   | autres | ignorer les bits inconnus de `Flags`, ne jamais les prendre pour une demande de réparation : seul `Fix` autorise à écrire |

7. Même architecture que Windows (x64, ARM64 ou x86). Pas de fenêtre. Une option non prise en charge (`/r`, par exemple) est signalée par un texte.

## 3. Reconnaissance du disque

`Signatures` contient une ou plusieurs possibilités séparées par des espaces. Une possibilité est faite d'un ou plusieurs `position:octets` reliés par `+`, qui doivent tous correspondre. Position en décimal depuis le début du volume, octets en hexadécimal.

| Système | `Signatures` |
|---|---|
| ext2/3/4 | `1080:53EF+1100:00000000 1080:53EF+1100:01000000` |
| XFS | `0:58465342` |
| APFS | `32:4E585342` |
| HFS+, HFSX, HFS+ dans une enveloppe HFS | `1024:482B0004 1024:48580005 1024:4244+1148:482B` |
| FATX, XTAF (Xbox 360) | `0:46415458 0:58544146` |
| ReiserFS | `65588:5265497345724673 65588:526549734572324673 65588:526549734572334673 8244:5265497345724673 8212:5265497345724673` |

Positions d'ext, XFS, APFS, HFS+ (sauf son numéro de version) et ReiserFS relevées dans libblkid (util-linux 2.40). Chaque projet doit confirmer sa ligne, surtout FATX et les versions de HFS+, écrits de mémoire. ReiserFS a deux emplacements du superbloc (64 Kio, et 8 Kio pour l'ancien format) : plusieurs possibilités suffisent. Une signature ne sert qu'au tri ; la DLL garde le dernier mot, et peut donc faire un contrôle plus complexe.

Règles de sûreté :

- au moins 4 octets par possibilité ; position + longueur limitée à 1 Mio ; une valeur mal écrite fait ignorer l'inscription, jamais « tout accepter » ;
- **deux DLL différentes correspondent : refuser**, n'en appeler aucune, nommer les deux et conseiller l'outil du driver. Un vieux superbloc resté sur le disque ferait sinon « réparer » avec le mauvais outil ;
- **refuser avant tout**, avant même de lire les inscriptions (une vieille marque ReiserFS à 64 Kio peut survivre à un formatage rapide en NTFS) : `LUKS` + `BA BE` à 0 ; `-FVE-FS-` (BitLocker), `NTFS    ` ou `EXFAT   ` à 3 ; `FAT32   ` à 82 ;
- aucune correspondance : ne rien écrire, afficher qu'aucun driver installé ne sait vérifier ce volume, rendre 3 ;
- si la DLL inscrite répond qu'elle ne reconnaît pas le disque, s'arrêter là, sans essayer la suivante.

### Travail de uraw.dll

1. Mettre `*ExitStatus` à 3. Ouvrir le volume en `GENERIC_READ`, partage lecture et écriture. Lire par blocs de 4096 octets alignés.
2. **Fermer ce handle avant d'appeler le driver**, sinon son verrouillage échoue.
3. Charger la DLL, appeler son `ChkdskEx` avec les **mêmes** arguments, sans les modifier (chaîne, `Message`, `Options`).
4. Type de retour : `BOOL` pour tous. `uraw.dll` ne teste que l'octet bas (une DLL écrite avec `BOOLEAN` laisse les autres octets indéfinis) et rend lui-même un `BOOL` propre, 0 ou 1.
5. Rendre sans changement `*ExitStatus` et `GetLastError()` (à sauver avant `FreeLibrary`).

N'exporter que `ChkdskEx`, pas `FormatEx`.

## 4. Installation et désinstallation

VolFormat est le **seul propriétaire** de `System32\uraw.dll`. Les drivers n'installent, ne remplacent et ne suppriment jamais ce fichier. Il n'y a donc pas de compteur à tenir, et l'ordre d'installation des drivers ne compte pas.

| Qui | Installation | Désinstallation |
|---|---|---|
| Driver | copie sa DLL, écrit sa clé `Checkers\<nom>`, installe VolFormat s'il est absent ou plus ancien que la première version avec `Checkers` | supprime sa clé et sa DLL, puis `DeleteRegKey /ifempty` sur `Checkers` et `VolFormat` ; laisse VolFormat |
| VolFormat | installe `uraw.dll`, de l'architecture de Windows | supprime `uraw.dll` s'il est à lui ; laisse les clés des drivers |

- Désinstaller VolFormat arrête `chkdsk` pour ces disques. Les outils propres aux drivers continuent de marcher.
- **Version** : `setup/volformat.nsi` ne compare pas les versions aujourd'hui. Ajouter un refus de retour en arrière : un driver qui contient l'adresse d'une vieille version ne doit pas remplacer une plus récente.
- **Drivers existants** : ils n'installent VolFormat que s'il est absent. Il faut qu'ils comparent `DisplayVersion`, sinon un VolFormat 1.0 déjà présent n'aura jamais `uraw.dll`.
- **Propriété** : reconnaître notre fichier par sa ressource de version (`ProductName` = `VolFormat`, `InternalName` = `uraw`). Un `uraw.dll` d'un autre programme est laissé en place, avec un message ; l'installation réussit quand même. Exception pour Ext4Fsd, partie 5.
- **Écriture** : copier sous un nom temporaire dans `System32`, puis renommer. Si le fichier est utilisé par un `chkdsk` en cours, renommer l'ancien et le supprimer au redémarrage (`Delete /REBOOTOK`).
- Un installateur NSIS est en 32 bits : désactiver la redirection (`DisableX64FSRedirection`) ou passer par `$WINDIR\sysnative`.

### Sécurité

`chkdsk` tourne en administrateur, donc toute DLL chargée aussi.

- `Library` : chemin complet `X:\...` seulement. Refuser les chemins relatifs, réseau (`\\...`) et `\\?\`. Charger avec `LoadLibraryExW(chemin, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)` : ni le dossier courant ni `PATH` ne servent.
- `chkdsk` 32 bits (`SysWOW64\chkdsk.exe`) sur un Windows 64 bits : il lui faudrait un `uraw.dll` 32 bits, qui ne peut pas charger les DLL x64 des drivers. Prévoir un petit `uraw.dll` 32 bits dans `SysWOW64`, qui affiche seulement d'utiliser le `chkdsk` 64 bits et rend 3 sans rien lire.
- La DLL doit être dans un dossier où seuls les administrateurs écrivent (`System32` ou `Program Files`).
- Lire seulement `HKEY_LOCAL_MACHINE`, jamais `HKEY_CURRENT_USER`. Ne pas élargir les droits des clés.

## 5. Transition d'Ext4Fsd

La [PR 120](https://github.com/bobranten/Ext4Fsd/pull/120) (pas encore fusionnée) installe `uext.dll` sous le nom `uraw.dll`, l'écrase et le supprime sans regarder à qui il est. Un correctif de l'installateur est prêt, pas encore dans la PR (commit `b6243db`, branche `fix/keep-foreign-uraw` du fork) : Ext4Fsd ne touche `uraw.dll` que s'il est identique, octet pour octet, à son `uext4.dll`. Essayé sous Windows Server 2022 avec de faux fichiers de driver.

1. **D'abord** ce correctif : un `uraw.dll` de VolFormat n'est plus écrasé ni supprimé.
2. **Puis** Ext4Fsd écrit toujours sa clé, sans effet tant que VolFormat n'a pas `Checkers` :
   `Checkers\ext2/ext3/ext4`, `Library` = `C:\Windows\System32\uext4.dll`, `Signatures` = ligne de la partie 3. `uext.dll` ne change pas : son `ChkdskEx` respecte déjà les règles de la partie 2. Il a besoin de `System32\e2fsck.exe`.
3. VolFormat reconnaît le `uraw.dll` d'Ext4Fsd de la même façon (identique à `System32\uext4.dll`) et le remplace **seulement si** une clé `Checkers` pointe vers `uext4.dll` ; sinon ext perdrait `chkdsk`.
4. Si VolFormat a remplacé ce fichier, il le remet à sa désinstallation, en copiant `uext4.dll` (s'il existe encore) sous le nom `uraw.dll`. Sinon il faudrait réinstaller Ext4Fsd pour retrouver `chkdsk`.
5. Plus tard, quand Ext4Fsd installe un VolFormat qui a `uraw.dll`, il cesse d'installer le sien.

Tant que l'étape 1 n'est pas dans la version installée d'Ext4Fsd, l'installer ou le désinstaller après VolFormat casse le module commun.

## 6. Place pour defrag

À l'étude dans Ext4Fsd, rien n'est décidé. On ne sait pas encore ce que `defrag.exe` fait d'un volume non Microsoft ; `uraw.dll` n'est probablement pas appelé. Seule réserve à prévoir : les valeurs de `Checkers\<nom>` dont le nom commence par `Optimize`, et la même reconnaissance par `Signatures`, à écrire dans un fichier source séparé pour la réutiliser. Le choix entre défragmentation et TRIM revient à l'outil du driver. Ne rien intercepter en attendant.

## 7. Essais sur GitHub Actions

Machine `windows-2022` standard, gratuite pour un dépôt public ; l'essai y est administrateur et peut créer des disques virtuels avec `diskpart`. Ne pas lancer sur un vrai PC.

- `essai/probe.c` : un `uraw.dll` qui affiche les arguments reçus, puis peut appeler la DLL d'un driver (`PROBE_CHAIN`).
- `essai/probe.ps1`, `essai/probe.yml` : l'essai complet. `essai/resultat.txt` : sa sortie, à venir.
- Les disques virtuels, `uext.dll` (source) et `e2fsck.exe` sont dans la branche publique `ci/common-chkdsk` de https://github.com/Alfly-Alyx/Ext4Fsd.

À vérifier pour le module lui-même :

1. ext sain et abîmé, avec et sans `/f` ; un second système de fichiers factice ; les deux inscrits ensemble.
2. Contenu de la partition identique (SHA-256) après chaque refus : aucune signature, deux signatures, LUKS, DLL absente, chemin relatif ou réseau, signature mal écrite.
3. NTFS, FAT32 et exFAT : inscrire exprès une signature qui leur correspond, et constater que le module n'est jamais appelé.
4. Installation et désinstallation de deux drivers dans les deux ordres ; retour à une version plus ancienne ; `uraw.dll` d'un autre programme ; fichier en cours d'utilisation.
