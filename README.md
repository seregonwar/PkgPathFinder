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
  Settings). E' un `<button>` (non un `<link>`) perche' `PageDefault.OnPress`
  tratta ogni `<link>` della pagina `id_pkginstaller` come target di
  installazione; la pressione viene consumata e la pagina radice aperta con
  `UIManager.Instance.Push`.
- **Browse internal storage**: naviga `/data` cartella per cartella; mostra
  sottocartelle e file `.pkg` (case-insensitive), con dimensione e path.
- **Scan internal storage for PKG**: ricerca ricorsiva sotto `/data` con limiti
  di sicurezza (profondita' 10, 400 cartelle, 20000 entry, 128 risultati).
- Selezione di un `.pkg`: conferma nativa, poi avvio dell'installazione tramite
  `libSceAppInstUtil.sprx` gia' caricato nel processo ShellUI
  (`kernel_dynlib_handle` + `kernel_dynlib_dlsym`, `sceAppInstUtilInitialize` +
  `sceAppInstUtilInstallByPackage`, path `/user/data/...` o `/data/...`, con
  `content_id` letto dall'header per i PKG PS4 e ABI `MetaInfo` 0x70 byte /
  `PlayGoInfo` 0x2708 byte azzerati).
- Ispezione header PKG nel log (`\x7fCNT`, `\x7fFIH`, `\x7fLIH`, magic letto
  all'offset del contenitore CNT): permette di distinguere subito un
  contenitore non conforme (es. `0x80F00100`) da un problema di path/ABI.
- Fallback sul flusso nativo del Package Installer
  (`PkgInstallerUI3.Plugin.SetInstallTarget(string)` con path `/data/...`) se
  la chiamata diretta fallisce.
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
   `<button id="id_pkgpathfinder_internal" title="Internal disk PKG search" .../>`.
3. Le risorse manifest `PkgInstaller.data.pkgpathfinder*.xml` (nomi con punti,
   non con slash) vengono generate al volo in `MemoryStream` Mono e servite
   allo stesso stack Settings; `GetHandler` restituisce per gli id
   `id_pkgpathfinder_*` un'istanza no-op di `SettingsHandler`.
4. La pressione dei bottoni `.pkg` viene intercettata in
   `SettingPage.OnPressed`; l'id `id_pkgpathfinder_*` viene consumato dopo
   l'avvio dell'installazione.
5. `PkgInstallerUI3.Plugin.GetHandler` viene agganciato per memorizzare
   l'istanza viva del plugin nativo (GCHandle pinnato), usata come fallback per
   `SetInstallTarget(string)`.
6. Mapping path: il filesystem viene letto nella vista ShellUI
   `/user/data/...`; AppInstUtil viene chiamata con `/user/data/...` e poi
   `/data/...`; il fallback nativo riceve il path di sistema `/data/...`.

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
`/user/data` e le API AppInstUtil vengono invocate dal processo ShellUI (come
fa il Package Installer nativo). `libSceAppInstUtil.sprx` e' gia' caricato in
`SceShellUI`: viene risolto con `kernel_dynlib_handle(getpid(),
"libSceAppInstUtil.sprx", &handle)` e `kernel_dynlib_dlsym`; il tentativo di
`sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx")` resta
solo come fallback e nel sandbox ShellUI fallisce con `0x80020002`.

## Note e limiti

- Il payload deve essere iniettato in `SceShellUI`; se viene eseguito in un
  altro processo i simboli Mono/ShellUI non vengono trovati e il log lo indica.
- Il caricamento XML e i bottoni usano gli stessi hook/eventi del framework
  Settings nativo; non viene sostituita la pagina con una voce esterna.
- La scansione ricorsiva e' volutamente limitata per non bloccare il thread UI.
- Se `sceAppInstUtilInstallByPackage` viene rifiutata, viene tentato il flusso
  nativo `SetInstallTarget`; in caso di rifiuto di entrambi i percorsi il toast
  mostra il codice di errore AppInstUtil.
- Un errore `0x80F00100` (`SCE_NP_DRM_CONTENT_ERROR_HEADERFORMAT`) con header
  PKG valido nel log indica che il contenitore non e' accettato dal firmware
  (es. FPKG non conforme o non supportato), non un problema di path.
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
