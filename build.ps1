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

$env:SCE_PROSPERO_SDK_DIR = $Sdk
$env:PATH = "$Sdk\win;$env:PATH"

$outPath = Join-Path $root $Output
$outDir = Split-Path -Parent $outPath
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }

$sources = @(
    "src/main.cpp",
    "src/logging.cpp",
    "src/paths.cpp",
    "src/resources.cpp",
    "src/pkginstaller_xml.cpp",
    "src/mono_api.cpp",
    "src/internal_pages.cpp",
    "src/installer.cpp",
    "src/hooks.cpp",
    "third_party/onion_detour/source/detour.cpp",
    "third_party/onion_detour/source/hde64.cpp",
    "third_party/onion_detour/source/x64_relocator.cpp",
    "third_party/onion_detour/source/hotpatch.cpp",
    "third_party/onion_detour/source/trampoline_arena.cpp"
)
$sourcePaths = $sources | ForEach-Object { Join-Path $root $_ }

$args = @(
    "--target=x86_64-sie-ps5",
    "-isysroot", $Sdk,
    "-stdlib++-isystem", "$Sdk\target\include\c++\v1",
    "-I", "$root\src",
    "-I", "$root\third_party\onion_detour\include",
    "-L", "$Sdk\target\lib",
    "-L", "$Sdk\target\user\homebrew\lib",
    "-fno-stack-protector",
    "-fno-plt",
    "-femulated-tls",
    "-fPIE",
    "-fPIC",
    "-frtti",
    "-fexceptions",
    "-O2",
    "-std=c++20",
    "-Wall",
    "-Wextra",
    "-Wno-unused-parameter",
    "-o", $outPath
) + $sourcePaths + @(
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

Write-Host "Building $outPath ..."
& $clangxx @args
if ($LASTEXITCODE -ne 0) { throw "clang++ failed with exit code $LASTEXITCODE" }
if (-not (Test-Path $outPath)) { throw "Build did not produce $outPath" }
Write-Host ("Built {0} ({1} bytes)" -f $outPath, (Get-Item $outPath).Length)
