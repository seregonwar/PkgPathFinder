# Analisi statica e scelte di integrazione

Firmware di riferimento analizzato: 13.60 (dump in `pupdec13.60`), con
`kdiff` per ELF/stringhe/disassemblaggio.

## Package Installer nativo

Assembly: `system_ex_b/common_ex/lib/Sce.Vsh.ShellUI.Legacy.dll.sprx`
(ELF64, immagine Mono AOT; metadati BSJB incorporati).

Risorse/manifest rilevanti:

- Resource XML nativo:
  `Sce.Vsh.ShellUI.Legacy.src.Sce.Vsh.ShellUI.Settings.Plugins.PkgInstaller.data.pkginstaller.xml`
  (stringa in `#Strings` a file offset `0x5eb3e6`; XML a `0x543d13..0x54403e`).
- Link Debug Settings > Game >
  `<link id="id_game_package_installer" title="Package Installer" file="PkgInstaller/data/pkginstaller.xml" />`.
- XML nativo (811 byte): root `system_settings plugin="pkginstaller_plugin"`;
  `setting_list id="id_pkginstaller"` con `message id_message`, `option
  id="_option"` (sort), e `setting_list id="id_install"` con
  `user_custom id="id_install_panel"` + footer.

Classi `Sce.Vsh.ShellUI.Settings.PkgInstallerUI3.*` nei metadati:

- `FileItem`: `string mName`, `DateTime mUpdateTime`.
- `PageDefault : SettingsHandler`: `mPlugin`, `mFileList`, `mJob`, `mTimer`,
  `mShowOption`, `mSortOrder`; `SearchFinish(List<FileItem>)`,
  `OnPageActivating`, `OnPreCreate/OnPostCreate/OnPress`,
  `NewElementData*`.
- `SearchJob : Sce.PlayStation.PUI.Job`: `Run()`, `Finish(...)`,
  `SearchUsb()`, `SearchDisc()`, `SearchUsb(uint)`, `SearchDir(string,string)`.
  Le stringhe del gruppo PkgInstaller includono `/disc`, `.pkg`, `/mnt`:
  la ricerca stock copre supporti esterni/disc, non directory interne
  arbitrarie.
- `PageExecute : SettingsHandler`: `mTargetList` (`List<string>`),
  `SetTarget(List<string>)`, `PrepareInstall`, `ExecuteInstall() -> Task<int>`,
  `Install`, gestione progresso/slot/errori (`mSlot`, `mSlotInfo`, ecc.).
- `Plugin : Sce.Vsh.ShellUI.Settings.CoreUI3.SettingsPlugin`:
  `GetHandler(string)`, `SetInstallTarget(string)`,
  `SetInstallTarget(List<string>)`; `PluginName = "pkginstaller_plugin"`,
  `ResourceFile = "/Application/resource/Sce.Vsh.ShellUI.Settings.PkgInstaller.rco"`.

`Sce.Vsh.ShellUI.Legacy.dll.sprx` e' AOT (tutti i MethodDef hanno RVA
`0x2050`/`0`); a runtime gli indirizzi nativi dei metodi gestiti si ottengono
con `mono_compile_method` (come in OnionHEN), quindi gli hook vengono installati
sui metodi Mono e non richiedono la ricostruzione della mappa AOT.

## Launcher / iniezione in SceShellUI

Il payload inviato a `elfldr` viene spawnato in un processo `payload.elf`
basato su SceSpZeroConf (`/system/vsh/app/NPXS40112/eboot.bin`), non dentro
SceShellUI. Per questo `PkgPathFinder.elf` e' un launcher in due fasi:

- trova `SceShellUI` via `sysctl(KERN_PROC_PROC)` (`ki_comm`/`ki_tdname`);
- eleva l'authid a `PTRACE_AUTHID (0x4800000000010003)` e allega il processo;
- carica il modulo `PkgPathFinderShellUI.elf` embedded con ptrace/mmio remoto
  (`pt.c` + `stager` da OnionHEN libNineS);
- il loader risolve `R_X86_64_RELATIVE`, `GLOB_DAT`, `JUMP_SLOT` e `64`:
  per ogni import `STN_UNDEF` calcola il NID (`nid_encode`) e interroga
  `kernel_dynlib_resolve(pid, handle, nid)` sui moduli caricati in SceShellUI
  (`libSceLibcInternal.sprx`, `libkernel_sys.sprx`, `libSceNet.sprx`, ecc.).

Il modulo ShellUI (402 KB) viene incluso nel launcher come bytes `.rodata`
(`.incbin`) e il launcher termina dopo aver creato il thread remoto.

## Scelta implementativa

Per non dipendere dalla semantica interna di `SearchJob.SearchDir` e non
rischiare di costruire `FileItem` con un path non compatibile con
`PageExecute`/AppInstUtil:

1. Si intercetta il manifest XML del Package Installer e si aggiunge un
   `<link>` alla pagina radice nativa `id_pkginstaller`. La pagina nativa resta
   intatta (stessi ID, sort, pannello custom, footer).
2. Le pagine figlie sono servite dallo stesso hook manifest come risorse
   `PkgInstaller.data.pkgpathfinder*.xml` con `plugin="pkginstaller_plugin"`.
   L'hook `PkgInstallerUI3.Plugin.GetHandler` restituisce per gli id
   `id_pkgpathfinder_*` un'istanza no-op della classe base `SettingsHandler`,
   mentre la voce nella pagina nativa e' un `<button>` (un `<link>` verrebbe
   pre-risolto e trattato da `PageDefault.OnPress` come target di
   installazione). La pagina radice viene aperta con
   `UIManager.Instance.Push("PkgInstaller/data/pkgpathfinder.xml")`, cosi' lo
   stack Settings e il tasto indietro restano nativi.
3. La scansione/browse avviene in C++ nel processo ShellUI su `/user/data`
   (sandbox view di `/data`), con protezione da symlink, nomi non validi e
   limiti dimensionali.
4. L'installazione usa prima `libSceAppInstUtil.sprx` in modo diretto
   (`sceAppInstUtilInitialize` + `sceAppInstUtilInstallByPackage`), provando
   `/user/data/...` e poi `/data/...`, con `MetaInfo` azzerato incluso il tail
   (`unknown_30` + `reserved[7]`), `PlayGoInfo` di 0x2708 byte e `content_id`
   letto dall'header per i PKG PS4. Prima della chiamata viene ispezionato
   l'header del contenitore (`\x7fCNT`, `\x7fFIH` con offset CNT a `+0x58`,
   `\x7fLIH` con offset CNT a `+0x30`) e il magic letto all'offset CNT viene
   scritto nel log: un rifiuto `0x80F00100`
   (`SCE_NP_DRM_CONTENT_ERROR_HEADERFORMAT`) da
   `AppSubcontainerGetNpDrmContentInfo` in `SceShellCore` indica quindi un
   contenitore non conforme, non un problema di ABI. In fallback usa il flusso
   nativo `Plugin.SetInstallTarget(string)` sull'istanza catturata in
   `GetHandler`, passando il path di sistema `/data/...`.

## Vista path ShellUI vs sistema

Da OnionHEN (`pkg_installer.cpp`, `usb_storage.cpp`, commenti `prx.cpp`):

- `/data` (sistema/AppInstUtil) <-> `/user/data` (ShellUI);
- `/mnt/usbN` <-> `/usbN` (ShellUI);
- `/mnt/ext0` <-> `/ext0` (ShellUI).

PkgPathFinder lavora solo sul disco interno: `system_path = /data/<rel>` per
la logica applicativa, `shell_path = /user/data/<rel>` per il filesystem di
ShellUI. `libSceAppInstUtil` viene invocata con entrambe le viste (prima
`/user/data/...`, poi `/data/...`); il fallback nativo `SetInstallTarget`
riceve il path di sistema `/data/...`, mentre `SceShellCore` apre il file nel
proprio namespace. Anche `MetaInfo` va azzerato oltre `icon_url` (8 qword),
perche' il firmware 13.60 legge quei byte (il campo a `+0x30` se non nullo
attiva il percorso patch), e `PlayGoInfo` deve essere di 0x2708 byte perche'
`libSceAppInstUtil` ne inoltra esattamente 0x2708 via IPC.

## Kernel

Per questo flusso non serve una modifica kernel:

- ShellUI puo' gia' leggere `/user/data` con `opendir/lstat` (stesso meccanismo
  usato dal file browser OnionHEN);
- l'installazione passa da AppInstUtil, gia' invocata dal Package Installer
  nativo nello stesso processo;
- l'unica primitiva sensibile e' `kernel_mprotect` (gia' disponibile via SDK
  /kstuff) usata dal detour per rendere scrivibili le pagine di codice AOT;
  in alternativa viene tentata `sceKernelMprotect`.

## Riferimenti OnionHEN usati come base

- `hook_manifest.cpp`: hook `GetManifestResourceStream`, `MemoryStream` via
  `New_Mono_XML_From_String`, routing risorse XML.
- `prx.cpp`: risoluzione simboli Mono/libkernel, `mono_compile_method`,
  `Get_Address_of_Method`, `InstallDetourWithHandle`.
- `hook_onpress.cpp` / `hook_onprecreate.cpp`: hook `SettingPage.OnPressed`,
  lettura proprieta' `Id` degli elementi, consumo degli id custom.
- `file_browser.cpp` / `file_browser_ui.cpp`: modello listing directory,
  link per cartelle e bottoni con conferma per file.
- `pkg_installer.cpp`: validazione path, mapping vista ShellUI, struct
  `MetaInfo`/`PlayGoInfo` e chiamata `sceAppInstUtilInstallByPackage`.
- `ps5_settings_ui.cpp`: schema XML `system_settings`/`setting_list`/`link`/
  `button`/`label` e escaping attributi.
