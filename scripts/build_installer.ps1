param(
    [string]$Version = "0.5.1",
    [string]$PackageBaseName = "CWS-Softphone"
)

$ErrorActionPreference = "Stop"

& "c:\Dev\tSIP\scripts\build_release_package.ps1" -Version $Version -PackageBaseName $PackageBaseName

$iscc = @(
    (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe"),
    "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $iscc) {
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) { $iscc = $cmd.Source }
}

if (-not $iscc) {
    Write-Error "Inno Setup 6 (ISCC.exe) not found. Install JRSoftware.InnoSetup and re-run scripts\build_installer.ps1."
    exit 2
}

& $iscc "/DSourceDir=..\dist\$PackageBaseName-$Version-win64-portable" "c:\Dev\tSIP\installer\tSIP.iss"
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

$setupExe = "c:\Dev\tSIP\dist\$PackageBaseName-$Version-win64-setup.exe"
$setupHash = (Get-FileHash $setupExe -Algorithm SHA256).Hash
Write-Output "INSTALLER_EXE=$setupExe"
Write-Output "INSTALLER_SHA256=$setupHash"
