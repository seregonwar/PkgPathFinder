# PkgPathFinder

[![Latest release](https://img.shields.io/github/v/release/seregonwar/PkgPathFinder?style=for-the-badge&logo=github&label=release)](https://github.com/seregonwar/PkgPathFinder/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/seregonwar/PkgPathFinder/total?style=for-the-badge&logo=github&label=downloads)](https://github.com/seregonwar/PkgPathFinder/releases)
[![License](https://img.shields.io/github/license/seregonwar/PkgPathFinder?style=for-the-badge&logo=gnu&label=license)](LICENSE)
![Platform](https://img.shields.io/badge/platform-PS5-003791?style=for-the-badge&logo=playstation&logoColor=white)

PkgPathFinder is an extension for the **native PS5 Package Installer**
(Debug Settings > Game > Package Installer) that lets you search, browse, and
install `.pkg` files stored anywhere on the internal drive (`/data`; `/user/data`
inside the ShellUI sandbox).

The payload is injected into the `SceShellUI` process and modifies the real
Package Installer page: it intercepts the native XML manifest
`Sce.Vsh.ShellUI.Legacy.src.Sce.Vsh.ShellUI.Settings.Plugins.PkgInstaller.data.pkginstaller.xml`
and returns the same document with one additional entry:

```
Internal disk PKG search
```

That entry opens a `.pkg` browser/search inside the Settings page stack of the
`pkginstaller_plugin` plugin. The generated pages reuse the native PS5 Settings
XML schema (links for folders, confirmation buttons for `.pkg` files).

## Features

- Adds **Internal disk PKG search** directly to the native Package Installer page
  (no separate Toolbox/Debug Settings entry). It is a `<button>`, not a `<link>`,
  because `PageDefault.OnPress` treats every `<link>` on the `id_pkginstaller`
  page as an installation target; the press is consumed and the root page is
  opened with `UIManager.Instance.Push`.
- **Browse internal storage**: navigates `/data` folder by folder, showing
  subfolders and `.pkg` files (case-insensitive) with size and path.
- **Scan internal storage for PKG**: recursive search under `/data` with safety
  limits (depth 10, 400 folders, 20,000 entries, 128 results).
- Selecting a `.pkg`: native confirmation, then starts the installation through
  the already-loaded `libSceAppInstUtil.sprx`
  (`kernel_dynlib_handle` + `kernel_dynlib_dlsym`, `sceAppInstUtilInitialize` +
  `sceAppInstUtilInstallByPackage`, paths `/user/data/...` or `/data/...`, with
  `content_id` read from the header for PS4 packages and zeroed ABI:
  `MetaInfo` 0x70 bytes / `PlayGoInfo` 0x2708 bytes).
- PKG header inspection in the log (`\x7fCNT`, `\x7fFIH`, `\x7fLIH`, and the CNT
  magic read at the computed container offset): immediately distinguishes a
  non-conforming container (e.g. `0x80F00100`) from a path/ABI issue.
- Fallback to the native Package Installer flow
  (`PkgInstallerUI3.Plugin.SetInstallTarget(string)` with path `/data/...`) if
  the direct call fails.
- Log at `/user/data/PkgPathFinder.log`.

## Installation

Grab the latest release from
[GitHub Releases](https://github.com/seregonwar/PkgPathFinder/releases/latest).

1. Send `PkgPathFinder.elf` to `elfldr` as a normal payload.
   The launcher must run in a payload `payload.elf` process (as done by
   `elfldr_spawn`): it **must not** be executed inside `SceShellUI` itself.
2. Check the startup toast: `PkgPathFinder v1.0.0 - by Seregon`.
3. Open **Debug Settings > Game > Package Installer**.
4. Select **Internal disk PKG search**.
5. Browse `/data` or start the recursive scan, select a `.pkg`, and confirm.
6. Check `/user/data/PkgPathFinder.log` for details.

### Requirements

- PS5 firmware 13.60 (analyzed and tested).
- An ELF loader (`elfldr` or compatible payload loader).
- `kstuff` (or equivalent FPKG support on the console) is still required by the
  system to launch installed FPKGs.

## Usage notes

After injection, check `/user/data/PkgPathFinder.log`: you should see
`[launcher] ...` lines followed by `mono: ...` and `PkgPathFinder hooks ready`.

- The payload must be injected into `SceShellUI`; if it runs in another process,
  Mono/ShellUI symbols are not found and the log reports it.
- The XML loading and buttons use the same hooks/events as the native Settings
  framework; the page is not replaced with an external entry.
- The recursive scan is intentionally limited so it does not block the UI thread.
- If `sceAppInstUtilInstallByPackage` is rejected, the native `SetInstallTarget`
  flow is tried; if both fail, the toast shows the AppInstUtil error code.
- An `0x80F00100` error (`SCE_NP_DRM_CONTENT_ERROR_HEADERFORMAT`) with a valid
  PKG header in the log means the container is not accepted by the firmware
  (e.g. non-conforming or unsupported FPKG), not a path problem.
- `GetManifestResourceStream`, `SettingPage.OnPressed`, `SettingsPlugin.GetString`
  and `PkgInstallerUI3.Plugin.GetHandler` require 16-byte-aligned AOT addresses
  (as with OnionHEN detours). The log reports the result of each hook.

## Architecture

The payload is split into two ELFs to fit the standard `elfldr` loader:

| File | Role |
| --- | --- |
| `PkgPathFinder.elf` | Launcher: starts in the `payload.elf` process spawned by `elfldr`, finds `SceShellUI`, attaches with `PTRACE_AUTHID`, and loads the embedded module via the ptrace injector derived from OnionHEN (`third_party/onion_inject`). |
| `PkgPathFinderShellUI.elf` | ShellUI module: runs in a `SceShellUI` thread, where the Mono hooks and GUI live. Embedded in the launcher as `.rodata`; can also be injected separately with an external ShellUI injector. |

### Launcher flow

`build/PkgPathFinder.elf` is a **launcher** to send to `elfldr` (it runs in a
separate `payload.elf` process). The launcher:

1. finds the `SceShellUI` PID via `sysctl(KERN_PROC_PROC)`;
2. temporarily elevates the authid to `PTRACE_AUTHID` and attaches `SceShellUI`
   with `ptrace`;
3. loads the embedded `build/PkgPathFinderShellUI.elf` into `SceShellUI` (full
   ELF, resolving dynamic imports via NID and `kernel_dynlib_resolve` for
   `R_X86_64_RELATIVE`, `GLOB_DAT`, `JUMP_SLOT` and `64`);
4. starts the module in a `SceShellUI` thread through the ptrace stager (same
   technique as OnionHEN `libNineS` + `libonion_elfldr`);
5. exits, leaving the ShellUI module active.

### ShellUI module flow

Inside the ShellUI process:

1. `System.Reflection.RuntimeAssembly.GetManifestResourceStream(string)` is
   hooked with an in-process x86-64 detour (no kernel changes).
2. When Settings requests the native Package Installer manifest, the hook
   returns a copy of the original XML (same ids/attributes) plus
   `<button id="id_pkgpathfinder_internal" title="Internal disk PKG search" .../>`.
3. The manifest resources `PkgInstaller.data.pkgpathfinder*.xml` (dot-separated
   names, not slashes) are generated on the fly into a Mono `MemoryStream` and
   served to the same Settings stack; `GetHandler` returns a no-op
   `SettingsHandler` instance for `id_pkgpathfinder_*` ids, avoiding
   `PageDefault`/`PageExecute`.
4. Presses on `.pkg` buttons are intercepted in `SettingPage.OnPressed`; the
   `id_pkgpathfinder_*` id is consumed after starting the installation.
5. `PkgInstallerUI3.Plugin.GetHandler` is hooked to capture the live native
   plugin instance (pinned GCHandle), used as fallback for
   `SetInstallTarget(string)`.
6. Path mapping: the filesystem is read through the ShellUI view
   `/user/data/...`; AppInstUtil is called with `/user/data/...` then `/data/...`;
   the native fallback receives the system path `/data/...`.

No kernel patch is required for this flow: ShellUI can already read
`/user/data` and the AppInstUtil APIs are invoked from the ShellUI process (as
the native Package Installer does). `libSceAppInstUtil.sprx` is already loaded in
`SceShellUI`: it is resolved with
`kernel_dynlib_handle(getpid(), "libSceAppInstUtil.sprx", &handle)` and
`kernel_dynlib_dlsym`; the fallback attempt with
`sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx")` fails in
the ShellUI sandbox with `0x80020002`.

More details on classes, resources, and static analysis are in
[`docs/analysis.md`](docs/analysis.md) (Italian).

## Building

Requirements:

- PS5 Payload SDK available in `PS5_PAYLOAD_SDK` (or at the default path used
  by `build.ps1`).
- LLVM/Clang installed (default `C:\Program Files\LLVM\bin`).

```powershell
pwsh -NoProfile -File .\build.ps1
# outputs:
#   build\PkgPathFinder.elf          (launcher to send to elfldr)
#   build\PkgPathFinderShellUI.elf   (embedded module / standalone ShellUI module)
```

Optional parameters:

```powershell
.\build.ps1 -Sdk C:\path\to\ps5-payload-sdk -ClangDir C:\path\to\llvm\bin `
            -Output build\PkgPathFinder.elf
```

On Linux/WSL with `prospero-cmake` and the full SDK, `CMakeLists.txt` is also
available (it builds the ShellUI module only; `build.ps1` also assembles and
embeds it into the launcher).

### Project layout

```
src/          ShellUI module sources (hooks, Mono interop, XML pages, installer)
launcher/     Self-injecting launcher and embedded ELF loader
third_party/  onion_detour (x86-64 detour) and onion_inject (ptrace injector)
cmake/        CMake helpers
docs/         Static analysis notes
build.ps1     Windows build script for both ELFs
```

## License and credits

This project is licensed under the GNU General Public License v3.0; see
[`LICENSE`](LICENSE).

The x86-64 detour in `third_party/onion_detour` and the ptrace loader/injector in
`third_party/onion_inject` are derived from OnionHEN (`libonion_detour`,
`libNineS`, `libonion_elfldr`, `libonion_proc`, GPL-3.0-or-later); see `LICENSE`
and the headers in those files. The embedded loader was extended to resolve
`R_X86_64_GLOB_DAT`, `R_X86_64_JUMP_SLOT` and `64` in addition to
`R_X86_64_RELATIVE`, required by the ShellUI module importing from
`libSceLibcInternal` and `libkernel_sys`. The manifest modification/Mono hook
techniques and the UI reference come from OnionHEN; static analysis of PS5
binaries uses `kdiff`.
