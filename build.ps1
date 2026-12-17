param(
    [string]$Output = "build/PkgPathFinder.elf",
    [string]$Sdk = $env:PS5_PAYLOAD_SDK,
    [string]$ClangDir = "C:\Program Files\LLVM\bin"
)

$ErrorActionPreference = "Stop"

if (-not $Sdk) {
    $candidates = @(
        "C:\Users\marco\source\repos\TEST-SC\_sdk-044\ps5-payload-sdk",
        "C:\Users\marco\source\repos\TEST-SC\sdk\ps5-payload-sdk"
    )
    foreach ($candidate in $candidates) {
        if (Test-Path "$candidate\target\lib\libkernel_sys.so") {
            $Sdk = $candidate
            break
        }
    }
}
if (-not $Sdk -or -not (Test-Path "$Sdk\target\lib\libkernel_sys.so")) {
    throw "PS5 payload SDK not found. Set PS5_PAYLOAD_SDK or pass -Sdk <path>."
}

$clang = Join-Path $ClangDir "clang.exe"
$clangxx = Join-Path $ClangDir "clang++.exe"
if (-not (Test-Path $clangxx)) {
    $found = Get-Command clang++ -ErrorAction SilentlyContinue
    if (-not $found) { throw "clang++ not found. Pass -ClangDir <LLVM bin directory>." }
    $clangxx = $found.Source
    $clang = Join-Path (Split-Path $found.Source) "clang.exe"
}

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root
$buildDir = Join-Path $root "build"
if (-not (Test-Path $buildDir)) { New-Item -ItemType Directory -Force -Path $buildDir | Out-Null }

$env:SCE_PROSPERO_SDK_DIR = $Sdk
$env:PATH = "$Sdk\win;$env:PATH"

$commonFlags = @(
    "--target=x86_64-sie-ps5",
    "-isysroot", $Sdk,
    "-L", "$Sdk\target\lib",
    "-L", "$Sdk\target\user\homebrew\lib",
    "-fno-stack-protector",
    "-fno-plt",
    "-femulated-tls",
    "-fPIE",
    "-fPIC",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Wno-unused-parameter"
)
$cxxFlags = @(
    "-stdlib++-isystem", "$Sdk\target\include\c++\v1",
    "-frtti",
    "-fexceptions",
    "-std=c++20"
)
$linkLibs = @(
    "-lSceLibcInternal",
    "-lSceNet",
    "-lunwind",
    "-lc++abi",
    "-lc++",
    "-lc",
    "-lc_stub_weak",
    "-lkernel_stub_weak",
    "-lkernel_sys"
)

function Invoke-Native([string]$Exe, [string[]]$Arguments, [string]$What) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$What failed with exit code $LASTEXITCODE" }
}

# 1) ShellUI module: hooks running inside SceShellUI.
$shelluiSources = @(
    "src/main.cpp",
    "src/logging.cpp",
    "src/paths.cpp",
    "src/resources.cpp",
    "src/pkginstaller_xml.cpp",
    "src/mono_api.cpp",
    "src/internal_pages.cpp",
    "src/installer.cpp",
    "src/navigation.cpp",
    "src/hooks.cpp",
    "third_party/onion_detour/source/detour.cpp",
    "third_party/onion_detour/source/hde64.cpp",
    "third_party/onion_detour/source/x64_relocator.cpp",
    "third_party/onion_detour/source/hotpatch.cpp",
    "third_party/onion_detour/source/trampoline_arena.cpp"
) | ForEach-Object { Join-Path $root $_ }
$shelluiOut = Join-Path $buildDir "PkgPathFinderShellUI.elf"
$shelluiArgs = $commonFlags + $cxxFlags + @(
    "-I", (Join-Path $root "src"),
    "-I", (Join-Path $root "third_party\onion_detour\include"),
    "-o", $shelluiOut
) + $shelluiSources + $linkLibs
Write-Host "Building ShellUI module $shelluiOut ..."
Invoke-Native $clangxx $shelluiArgs "ShellUI build"

# 2) Assembler object embedding the ShellUI module bytes.
$embedAsm = Join-Path $buildDir "embed_shellui.S"
$embedObj = Join-Path $buildDir "embed_shellui.o"
@'
.section .rodata
.balign 16
.global pkp_shellui_elf_start
pkp_shellui_elf_start:
.incbin "build/PkgPathFinderShellUI.elf"
.global pkp_shellui_elf_end
pkp_shellui_elf_end:
'@ | Set-Content -Path $embedAsm -Encoding Ascii
Invoke-Native $clang (@("--target=x86_64-sie-ps5", "-c", $embedAsm, "-o", $embedObj)) "Embed assembly"

# 3) C sources for the ptrace ELF injector.
$injectInclude = Join-Path $root "third_party\onion_inject\include"
$ptObj = Join-Path $buildDir "pt.o"
$injectorObj = Join-Path $buildDir "injector.o"
$cFlags = $commonFlags + @(
    "-std=gnu11",
    "-I", $injectInclude,
    "-c"
)
Invoke-Native $clang ($cFlags + @((Join-Path $root "third_party\onion_inject\source\pt.c"), "-o", $ptObj)) "pt.c compile"
Invoke-Native $clang ($cFlags + @((Join-Path $root "third_party\onion_inject\source\injector.c"), "-o", $injectorObj)) "injector.c compile"

# 4) Launcher payload: finds SceShellUI and injects the embedded module.
$launcherSources = @(
    "launcher/main_launcher.cpp",
    "launcher/loader.cpp",
    "third_party/onion_inject/source/ucred.cpp",
    "src/logging.cpp"
) | ForEach-Object { Join-Path $root $_ }
$outPath = if ([System.IO.Path]::IsPathRooted($Output)) { $Output } else { Join-Path $root $Output }
$outDir = Split-Path -Parent $outPath
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }
$launcherArgs = $commonFlags + $cxxFlags + @(
    "-I", (Join-Path $root "src"),
    "-I", $injectInclude,
    "-o", $outPath
) + $launcherSources + @($ptObj, $injectorObj, $embedObj) + $linkLibs
Write-Host "Building launcher $outPath ..."
Invoke-Native $clangxx $launcherArgs "Launcher build"

Write-Host ("Built {0} ({1} bytes)" -f $outPath, (Get-Item $outPath).Length)
Write-Host ("Built {0} ({1} bytes)" -f $shelluiOut, (Get-Item $shelluiOut).Length)
