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

## Architettura

Il payload e' diviso in due ELF per adattarsi al caricatore `elfldr` standard:

- `PkgPathFinder.elf` (launcher): parte in un processo `payload.elf` spawnato
  da `elfldr`, individua `SceShellUI`, allega il processo con `PTRACE_AUTHID` e
  vi carica il modulo embedded tramite l'iniettore ptrace derivato da OnionHEN
  (`third_party/onion_inject`); il loader risolve anche le importazioni
  dinamiche del modulo usando i NID e `kernel_dynlib_resolve` nel processo
  target.
- `PkgPathFinderShellUI.elf` (modulo): viene eseguito in un thread di
  `SceShellUI`; qui girano gli hook Mono e la GUI. Viene incorporato nel
  launcher come dati `.rodata` e puo' essere iniettato anche separatamente con
  un iniettore ShellUI esterno.

Dentro il processo ShellUI:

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
# output:
#   build\PkgPathFinder.elf          (launcher da inviare a elfldr)
#   build\PkgPathFinderShellUI.elf   (modulo embedded / iniettabile a parte)
```

Parametri opzionali:

```powershell
.\build.ps1 -Sdk C:\path\to\ps5-payload-sdk -ClangDir C:\path\to\llvm\bin `
            -Output build\PkgPathFinder.elf
```

Su Linux/WSL con `prospero-cmake` e SDK completo e' disponibile anche
`CMakeLists.txt`.

## Architettura in due fasi

`build\PkgPathFinder.elf` e' un **launcher** da inviare a `elfldr` (viene
eseguito in un processo `payload.elf` separato). Il launcher:

1. trova il PID di `SceShellUI` tramite `sysctl(KERN_PROC_PROC)`;
2. eleva temporaneamente l'authid a `PTRACE_AUTHID` e allega `SceShellUI` con
   `ptrace`;
3. carica nel processo `SceShellUI` il modulo embedded
   `build\PkgPathFinderShellUI.elf` (ELF completo, con risoluzione delle
   importazioni dynamic tramite NID e `kernel_dynlib_resolve`);
4. avvia il modulo in un thread di `SceShellUI` tramite lo stager ptrace
   (stessa tecnica di OnionHEN `libNineS` + `libonion_elfldr`);
5. termina, lasciando attivo il modulo ShellUI.

Il modulo `PkgPathFinderShellUI.elf` (generato anche come file separato in
`build\`) e' quello che installa gli hook Mono e modifica la GUI; puo' essere
iniettato anche direttamente in `SceShellUI` con un iniettore esterno.

## Installazione / iniezione

Inviare `build\PkgPathFinder.elf` a `elfldr` come payload normale. Il launcher
deve girare in un processo payload `payload.elf` (come avviene con
`elfldr_spawn`): NON deve essere eseguito dentro `SceShellUI` stesso.

Dopo l'iniezione:

- controllare `/user/data/PkgPathFinder.log`: devono comparire le righe
  `[launcher] ...` seguite da `mono: ...` / `PkgPathFinder hooks ready`;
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

Il detour x86-64 in `third_party/onion_detour` e il caricatore/iniettore
ptrace in `third_party/onion_inject` derivano da OnionHEN (`libonion_detour`,
`libNineS`, `libonion_elfldr`, `libonion_proc`, GPL-3.0-or-later); vedere
`LICENSE` e le intestazioni nei file. Il loader embedded e' stato esteso per
risolvere anche `R_X86_64_GLOB_DAT`/`JUMP_SLOT`/`64` oltre a
`R_X86_64_RELATIVE`, necessario per il modulo ShellUI con import da
`libSceLibcInternal`/`libkernel_sys`. Le tecniche di modifica manifest/hook
Mono e il riferimento per il controllo UI vengono da OnionHEN; l'analisi
statica dei binari PS5 usa `kdiff`.
