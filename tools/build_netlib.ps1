# Builds Wiistero (Trystero 0.27.0 wire protocol, tag v0.27.0a3) and its dependencies for the 3DS and collects the static
# libraries in netlib/lib/. Needs devkitPro (3ds-dev), CMake >= 3.21, Ninja and git, and network access on the first run.
#   powershell -File tools/build_netlib.ps1 [-Clean]
param([switch]$Clean)
$ErrorActionPreference = 'Stop'
$tag = 'v0.27.0a3'
$root = Split-Path $PSScriptRoot -Parent
$net = Join-Path $root 'netlib'
$dkp = if ($env:DEVKITPRO) { $env:DEVKITPRO } else { 'C:/devkitPro' }
$dkp = $dkp -replace '^/c/', 'C:/'
$env:DEVKITPRO = $dkp
$env:PATH = "$dkp/devkitARM/bin;$dkp/tools/bin;$env:PATH"

$src = Join-Path $net 'wiistero'
if ($Clean) { Remove-Item (Join-Path $net 'build'), (Join-Path $net 'lib') -Recurse -Force -ErrorAction SilentlyContinue }
if (Test-Path $src) {
    # A checkout of another release (or one that was patched by hand) is replaced, together with everything built from it
    $have = (git -C $src describe --tags --exact-match 2>$null)
    if ($have -ne $tag -or (git -C $src status --porcelain)) {
        Write-Host "replacing Wiistero checkout ($have) with $tag"
        Remove-Item $src, (Join-Path $net 'build'), (Join-Path $net 'lib') -Recurse -Force -ErrorAction SilentlyContinue
    }
}
if (-not (Test-Path $src)) {
    git clone --depth 1 --branch $tag https://github.com/faqro/wiistero.git $src
    if ($LASTEXITCODE) { throw 'git clone failed' }
}
$toolchain = (Join-Path $src 'cmake/3DSToolchain.cmake') -replace '\\', '/'
if (-not (Test-Path (Join-Path $net 'build/build.ninja'))) {
    cmake -S $net -B (Join-Path $net 'build') -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$toolchain"
    if ($LASTEXITCODE) { throw 'cmake configure failed' }
}
cmake --build (Join-Path $net 'build') -j8
if ($LASTEXITCODE) { throw 'cmake build failed' }

# Wiistero's wiistero_makefile target collects the ten static libraries and writes wiistero.mk (link order and --wrap options)
$out = Join-Path $net 'build/wiistero-build/wiistero-3ds'
$lib = Join-Path $net 'lib'
New-Item -ItemType Directory -Force $lib | Out-Null
Copy-Item (Join-Path $out 'lib/*.a') $lib -Force
Copy-Item (Join-Path $out 'wiistero.mk') $net -Force
Write-Host "netlib ready: $lib"