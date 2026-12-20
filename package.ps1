# Builds BodyguardsPlus.asi via build.bat, then packages the release zip.
# Usage:  powershell -ExecutionPolicy Bypass -File package.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$asset = 'kerosene-bodyguards-plus-v0.1.7.zip'
$dist  = Join-Path $root 'dist'

# 1. Build. Push-Location (not an absolute path in cmd) so spaces and '&' in the
# repo path survive; < nul keeps build.bat from pausing on a /c invocation.
Write-Host '==> build.bat'
Push-Location $root
try {
    & cmd /d /c "call build.bat < nul"
    $buildRc = $LASTEXITCODE
} finally {
    Pop-Location
}
if ($buildRc -ne 0) {
    Write-Error "build.bat failed with exit code $buildRc"
    exit 1
}

$asi = Join-Path $root 'build\BodyguardsPlus.asi'
if (-not (Test-Path $asi)) {
    Write-Error "missing build output: $asi"
    exit 1
}

# 2. Zip. Entries use '/'-joined names so every unzip tool (7-Zip, macOS, Linux)
# extracts into folders instead of writing a literal "mods\Name.asi" file.
# The addon has no shipped data files; settings.ini / state.ini are created at
# runtime under mods/Kerosene/addons/io.github.atatotata.bodyguardsplus/.
Write-Host '==> zipping'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$zip = Join-Path $dist $asset
if (Test-Path $zip) { Remove-Item -Force $zip }

$entries = @(
    @{ Source = $asi;                              Name = 'mods/BodyguardsPlus.asi' },
    @{ Source = (Join-Path $root 'README.txt');    Name = 'README.txt' },
    @{ Source = (Join-Path $root 'LICENSE');       Name = 'LICENSE' },
    @{ Source = (Join-Path $root 'THIRD-PARTY.md'); Name = 'THIRD-PARTY.md' }
)

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($e in $entries) {
        $entry = $archive.CreateEntry($e.Name, [System.IO.Compression.CompressionLevel]::Optimal)
        $out = $entry.Open()
        $in  = [System.IO.File]::OpenRead($e.Source)
        try { $in.CopyTo($out) } finally { $in.Dispose(); $out.Dispose() }
    }
} finally {
    $archive.Dispose()
}

# 4. SHA-256.
$hash = (Get-FileHash -Algorithm SHA256 -Path $zip).Hash.ToLower()
$size = (Get-Item $zip).Length
$shaFile = "$zip.sha256"
"$hash *$asset" | Out-File -Encoding ascii -NoNewline $shaFile

Write-Host ''
Write-Host "zip:    $zip"
Write-Host "size:   $size bytes"
Write-Host "sha256: $hash"
Write-Host "sha256 file: $shaFile"
exit 0
