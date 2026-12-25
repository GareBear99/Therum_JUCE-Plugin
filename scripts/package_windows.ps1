# Package Therum for Windows: VST3 + Standalone + INSTALL.txt -> zip + sha256.
# Signing runs only when SIGN_CERT_THUMBPRINT is set; otherwise the build is
# unsigned and INSTALL.txt says so plainly (SmartScreen warning on first run).
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$BuildDir = "build",
    [string]$OutDir = "dist"
)
$ErrorActionPreference = "Stop"
$Art = Join-Path $BuildDir "Therum_artefacts/Release"
$Name = "Therum-v$Version-Windows"

if (-not (Test-Path (Join-Path $Art "VST3/Therum.vst3"))) { throw "missing VST3 under $Art" }
if (-not (Test-Path (Join-Path $Art "Standalone/Therum.exe"))) { throw "missing Standalone under $Art" }

New-Item -ItemType Directory -Force $OutDir | Out-Null
$Stage = Join-Path ([System.IO.Path]::GetTempPath()) ([System.Guid]::NewGuid())
$Pkg = Join-Path $Stage $Name
New-Item -ItemType Directory -Force $Pkg | Out-Null
try {
    Copy-Item -Recurse (Join-Path $Art "VST3/Therum.vst3") $Pkg
    Copy-Item (Join-Path $Art "Standalone/Therum.exe") $Pkg

    if ($env:SIGN_CERT_THUMBPRINT) {
        foreach ($f in @("Therum.exe")) {
            & signtool sign /sha1 $env:SIGN_CERT_THUMBPRINT /fd SHA256 `
                /tr http://timestamp.digicert.com /td SHA256 (Join-Path $Pkg $f)
            if ($LASTEXITCODE -ne 0) { throw "signtool failed for $f" }
        }
        $SigningNote = "Signed (Authenticode, SHA-256, timestamped)."
    } else {
        $SigningNote = "UNSIGNED build: Windows SmartScreen may warn on first run (More info > Run anyway). This limitation is stated plainly; a signed build requires a code-signing certificate."
    }

    @"
THERUM v$Version - FREE. No activation, no licence key, no account.
Windows 10 or later (x86_64).

INSTALL:
  VST3       -> C:\Program Files\Common Files\VST3\
  Standalone -> run Therum.exe from the extracted folder.

Then rescan plug-ins in your DAW.
$SigningNote
Verify your download against SHA256SUMS.txt published beside it.
Report problems at https://github.com/GareBear99/Therum_JUCE-Plugin/issues
with version, Windows version, DAW and format.
"@ | Set-Content -Encoding UTF8 (Join-Path $Pkg "INSTALL.txt")

    $Zip = Join-Path $OutDir "$Name.zip"
    if (Test-Path $Zip) { Remove-Item $Zip }
    Compress-Archive -Path $Pkg -DestinationPath $Zip
    $Hash = (Get-FileHash -Algorithm SHA256 $Zip).Hash.ToLower()
    "$Hash  $Name.zip" | Set-Content -Encoding ASCII "$Zip.sha256"
    Write-Host "Packaged $Zip"
    Write-Host "$Hash  $Name.zip"
} finally {
    Remove-Item -Recurse -Force $Stage -ErrorAction SilentlyContinue
}
