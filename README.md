# PkgPathFinder

Estensione del **Package Installer nativo** di PS5 (Debug Settings > Game >
Package Installer) per cercare, sfogliare e installare file `.pkg` salvati in
qualsiasi cartella del disco interno (`/data`, vista ShellUI `/user/data`).

Il payload viene iniettato nel processo `SceShellUI` e modifica la pagina reale
del Package Installer: intercetta il manifest XML nativo
`Sce.Vsh.ShellUI.Legacy.src.Sce.Vsh.ShellUI.Settings.Plugins.PkgInstaller.data.pkginstaller.xml`
e restituisce lo stesso documento con una voce in piu':

```
Internal disk PKG search
```

La voce apre, nello stack di pagine Settings del plugin `pkginstaller_plugin`,
un browser/ricerca per `.pkg` su `/data`. Le pagine generate riusano lo schema
XML di PS5 Settings (link per le cartelle, bottoni con conferma per i `.pkg`).

## Funzionalita'

- Aggiunge la voce **Internal disk PKG search** direttamente nella pagina
  nativa del Package Installer (nessuna voce separata nel Toolbox/Debug
  Settings).
- **Browse internal storage**: naviga `/data` cartella per cartella; mostra
  sottocartelle e file `.pkg` (case-insensitive), con dimensione e path.
- **Scan internal storage for PKG**: ricerca ricorsiva sotto `/data` con limiti
  di sicurezza (profondita' 10, 400 cartelle, 20000 entry, 128 risultati).
- Selezione di un `.pkg`: conferma nativa, poi tentativo di apertura del flusso
  di installazione del Package Installer nativo tramite
  `PkgInstallerUI3.Plugin.SetInstallTarget(string)`.
- Fallback automatico su `libSceAppInstUtil.sprx`
  (`sceAppInstUtilInitialize` + `sceAppInstUtilInstallByPackage`) con path di
  sistema `/data/...` se l'istanza del plugin nativo non e' disponibile o
  l'invocazione fallisce.
- Log su `/user/data/PkgPathFinder.log`.

## Come funziona (sintesi)

1. `System.Reflection.RuntimeAssembly.GetManifestResourceStream(string)` viene
   agganciato con un detour x86-64 (diretto, in-process, senza modifiche al
   kernel).
2. Quando Settings richiede il manifest nativo del Package Installer, il hook
   restituisce una copia dell'XML originale (stessi id/attributi) con in piu'
   `<link id="id_pkgpathfinder_internal" file="PkgInstaller/data/pkgpathfinder.xml" .../>`.
3. Le risorse manifest `PkgInstaller.data.pkgpathfinder*.xml` vengono generate
   al volo in `MemoryStream` Mono e servite allo stesso stack Settings.
4. La pressione dei bottoni `.pkg` viene intercettata in
   `SettingPage.OnPressed`; l'id `id_pkgpathfinder_*` viene consumato dopo
   l'avvio dell'installazione.
5. `PkgInstallerUI3.Plugin.GetHandler` viene agganciato solo per memorizzare
   l'istanza viva del plugin nativo (GCHandle pinnato), usata per
   `SetInstallTarget(string)`.
6. Mapping path: il filesystem viene letto nella vista ShellUI
   `/user/data/...`; l'installer riceve il path di sistema `/data/...`
   (equivalente a `/user` + path per la vista ShellUI).

Maggiori dettagli su classi, risorse e verifica statica sono in
[`docs/analysis.md`](docs/analysis.md).

## Build

Prerequisiti:

- PS5 Payload SDK in `PS5_PAYLOAD_SDK` (oppure il percorso di default usato da
  `build.ps1`).
- LLVM/Clang installato (default `C:\Program Files\LLVM\bin`).

```powershell
pwsh -NoProfile -File .\build.ps1
# output: build\PkgPathFinder.elf
```

Parametri opzionali:

```powershell
.\build.ps1 -Sdk C:\path\to\ps5-payload-sdk -ClangDir C:\path\to\llvm\bin `
            -Output build\PkgPathFinder.elf
```

Su Linux/WSL con `prospero-cmake` e SDK completo e' disponibile anche
`CMakeLists.txt`.

## Installazione / iniezione

`PkgPathFinder.elf` e' un payload utente pensato per essere eseguito **dentro il
processo `SceShellUI`** (come `shellui.elf` di OnionHEN): contiene hook Mono e
detour nativi e deve rimanere in esecuzione nel processo (`main` resta in
keep-alive). Iniettarlo con il proprio loader/iniettore ShellUI abituale
(elfldr/ptrace-style) dopo l'avvio di ShellUI.

Dopo l'iniezione:

- controllare `/user/data/PkgPathFinder.log` per `PkgPathFinder hooks ready`;
- aprire **Debug Settings > Game > Package Installer**;
- selezionare **Internal disk PKG search**;
- sfogliare `/data` o lanciare la scansione e selezionare un `.pkg`.

Nessuna patch kernel e' necessaria per questo flusso: ShellUI accede gia' a
`/user/data` e le API AppInstUtil devono essere invocate dal processo ShellUI
(come fa il Package Installer nativo). Il fallback carica
`/system/common/lib/libSceAppInstUtil.sprx` nel processo corrente.

## Note e limiti

- Il payload deve essere iniettato in `SceShellUI`; se viene eseguito in un
  altro processo i simboli Mono/ShellUI non vengono trovati e il log lo indica.
- Il caricamento XML e i bottoni usano gli stessi hook/eventi del framework
  Settings nativo; non viene sostituita la pagina con una voce esterna.
- La scansione ricorsiva e' volutamente limitata per non bloccare il thread UI.
- Se `SetInstallTarget` non apre il flusso nativo, viene usato AppInstUtil
  diretto; in tal caso il progresso e' gestito dal sistema/background.
- `GetManifestResourceStream`, `SettingPage.OnPressed`,
  `SettingsPlugin.GetString` e `PkgInstallerUI3.Plugin.GetHandler` richiedono
  indirizzi AOT allineati a 16 byte (come per i detour di OnionHEN). Il log
  riporta l'esito di ogni hook.

## Licenza e crediti

Il detour x86-64 in `third_party/onion_detour` deriva da OnionHEN
(`libonion_detour`, GPL-3.0-or-later); vedere `LICENSE` e le intestazioni nei
file. Le tecniche di modifica manifest/hook Mono e il riferimento per il
controllo UI vengono da OnionHEN; l'analisi statica dei binari PS5 usa `kdiff`.
