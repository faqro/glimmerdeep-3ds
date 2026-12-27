# Downloads the pre-built Wiistero library for the 3DS (Trystero 0.27.0 wire protocol) from the faqro/wiistero-homebrew release
# and unpacks it into netlib/ (include/, lib/ and wiistero.mk, which the Makefile uses). Nothing is compiled.
#   powershell -File tools/fetch_wiistero.ps1 [-Force]
# To change version: set $tag and $sha256 (the `archive.sha256` field of the release's wiistero-<version>-3ds-armv6k.pack.json).
param([switch]$Force)
$ErrorActionPreference = 'Stop'
$tag = 'v0.27.0a10'
$sha256 = 'ba84f22ae30d6bfc82013650e23ca9c314d29ec5515b76b8295e4b36fe4d17b9'
$repo = 'https://github.com/faqro/wiistero-homebrew'

$version = $tag.TrimStart('v')
$asset = "wiistero-$version-3ds-armv6k.tar.xz"
$net = Join-Path (Split-Path $PSScriptRoot -Parent) 'netlib'
$stamp = Join-Path $net '.wiistero-pack'

if (-not $Force -and (Test-Path $stamp) -and ((Get-Content $stamp -Raw).Trim() -eq "$tag $sha256") -and (Test-Path (Join-Path $net 'wiistero.mk'))) {
    Write-Host "netlib is up to date: Wiistero $tag"
    return
}

New-Item -ItemType Directory -Force $net | Out-Null
# The archive is downloaded into netlib/ and extracted from there with a relative name: GNU tar (devkitPro's MSYS2 puts one on PATH) reads "C:" in a path as a remote host
$archive = Join-Path $net $asset
try {
    Invoke-WebRequest -UseBasicParsing "$repo/releases/download/$tag/$asset" -OutFile $archive
    $got = (Get-FileHash $archive -Algorithm SHA256).Hash.ToLower()
    if ($got -ne $sha256) { throw "SHA-256 of $asset is $got, expected $sha256 (was the tag $tag moved?)" }

    # Replace the previous contents (an older pack, or a pre-pack source build)
    foreach ($p in 'include', 'lib', 'cmake', 'wiistero', 'build', 'wiistero.mk', 'wiistero-pack.json', 'LICENSE', 'NOTICE.txt', 'build.log') {
        Remove-Item (Join-Path $net $p) -Recurse -Force -ErrorAction SilentlyContinue
    }
    Push-Location $net
    try { tar -xf $asset } finally { Pop-Location }
    if ($LASTEXITCODE) { throw 'could not extract the pack (needs a tar that reads .tar.xz)' }
    Set-Content $stamp "$tag $sha256"
    Write-Host "netlib ready: Wiistero $tag from $repo"
} finally {
    Remove-Item $archive -Force -ErrorAction SilentlyContinue
}
