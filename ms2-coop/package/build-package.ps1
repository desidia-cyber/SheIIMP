# Build the standalone v1.1.14 friend-installable co-op package (drop-in dxgi.dll: no UE4SS, no Python relay).
#   .\build-package.ps1                 -> dist\ms2-coop-v1.1.14-<date>.zip
# Assembling: native\build\dxgi.dll, Install.ps1, README.md.

param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'dist')
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$srcRoot = Split-Path $root -Parent      # ms2-coop
$repoRoot = Split-Path $srcRoot -Parent
$nativeDir = Join-Path $srcRoot 'native'
$nativeDll = Join-Path $nativeDir 'build\dxgi.dll'

if (-not (Test-Path $nativeDll)) {
    throw "native DLL not built: $nativeDll - run: cd `"$nativeDir`"; .\build.bat test"
}

# 1. Extract kModVersion from coop_net.cpp (single source of truth)
$netCpp = Get-Content -Raw (Join-Path $nativeDir 'src\coop_net.cpp')
if ($netCpp -notmatch 'kModVersion\s*=\s*"([^"]+)"') {
    throw "Could not find kModVersion in coop_net.cpp"
}
$ver = $Matches[1]

# 2. Verify dxgi.dll is newer than every C/C++ source & header (prevents packaging stale DLLs)
$dllTime = (Get-Item $nativeDll).LastWriteTimeUtc
$newer = Get-ChildItem -Path $nativeDir -Include *.cpp,*.h,*.c -Recurse |
    Where-Object { $_.FullName -notmatch '\\(_bak|tests|build|thirdparty)\\' -and $_.LastWriteTimeUtc -gt $dllTime } |
    Select-Object -First 5
if ($newer) {
    $names = ($newer | ForEach-Object { $_.Name }) -join ', '
    throw "Stale dxgi.dll: source file(s) newer than build ($names). Rebuild with ms2-coop\native\build.bat test first."
}

# 3. Verify compiled dxgi.dll contains the exact version string
$dllBytes = [System.IO.File]::ReadAllBytes($nativeDll)
$dllAscii = [System.Text.Encoding]::ASCII.GetString($dllBytes)
if (-not $dllAscii.Contains("v$ver") -and -not $dllAscii.Contains($ver)) {
    throw "Compiled dxgi.dll does not contain version '$ver'. Rebuild after bumping kModVersion."
}

# 4. Verify all release docs/installers agree on v$ver
foreach ($vf in @(
    (Join-Path $repoRoot 'README.md'),
    (Join-Path $root 'Install.ps1'),
    (Join-Path $root 'README.md')
)) {
    if (Test-Path $vf) {
        $txt = Get-Content -Raw $vf
        if ($txt -notmatch [regex]::Escape("v$ver")) {
            throw "Version mismatch: $vf does not mention v$ver (coop_net.cpp has $ver)"
        }
    }
}
Write-Host "version verified: v$ver (DLL fresh & binary matches)"

$dllHash = (Get-FileHash $nativeDll -Algorithm SHA256).Hash.ToLowerInvariant()

$stage = Join-Path $env:TEMP ("ms2coop_v" + ($ver -replace '\.', '') + "_stage_" + (Get-Date -Format 'HHmmss'))
$files = Join-Path $stage 'files'
New-Item -ItemType Directory -Force -Path $files | Out-Null

# Standalone native proxy DLL (drop-in next to MortalShell2-Win64-Shipping.exe)
Copy-Item $nativeDll (Join-Path $files 'dxgi.dll') -Force
Write-Host "staged: dxgi.dll (sha256 $dllHash)"

# Installer + README
Copy-Item (Join-Path $root 'Install.ps1') $stage
if (Test-Path (Join-Path $root 'README.md')) { Copy-Item (Join-Path $root 'README.md') $stage }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$zip = Join-Path $OutDir ("ms2-coop-v$ver-" + (Get-Date -Format 'yyyyMMdd-HHmm') + ".zip")
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip -CompressionLevel Optimal
Remove-Item $stage -Recurse -Force

$size = [math]::Round((Get-Item $zip).Length / 1MB, 2)
Write-Host "package: $zip ($size MB)"
Write-Host "  dxgi.dll sha256: $dllHash"
Write-Host "  zip sha256     : $((Get-FileHash $zip -Algorithm SHA256).Hash)"
