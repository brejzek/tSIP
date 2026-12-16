param(
    [string]$Version = "0.5.1",
    [string]$PackageBaseName = "CWS-Softphone",
    [string]$ReleaseDir = "c:\Dev\tSIP\tsip_winui\build_winui\Release\x64",
    [string]$OutRoot = "c:\Dev\tSIP\dist"
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path (Join-Path $ReleaseDir "tsip_winui.exe"))) {
    throw "Release executable not found in $ReleaseDir"
}

$stageName = "$PackageBaseName-$Version-win64-portable"
$stageDir = Join-Path $OutRoot $stageName
$zipPath = Join-Path $OutRoot "$stageName.zip"

if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null

# Copy Release runtime files ONLY (exclude .pdb, .lib, .exp, and any debug DLLs)
$allowedExt = @(".exe", ".dll", ".pri", ".winmd", ".xbf", ".png", ".json")
Get-ChildItem -Path $ReleaseDir -File | ForEach-Object {
    $name = $_.Name
    if ($name -match '(D|d)\.dll$' -or $name -ieq 'ucrtbased.dll') {
        throw "Debug DLL detected in Release output: $name"
    }
    if ($allowedExt -contains $_.Extension.ToLowerInvariant()) {
        Copy-Item $_.FullName -Destination (Join-Path $stageDir $name) -Force
    }
}

# Copy locale / resource subdirectories (e.g. en-us, af-ZA, etc.)
Get-ChildItem -Path $ReleaseDir -Directory | ForEach-Object {
    Copy-Item $_.FullName -Destination (Join-Path $stageDir $_.Name) -Recurse -Force
}

# Copy documentation and legal notices
Copy-Item "c:\Dev\tSIP\LICENSE" -Destination (Join-Path $stageDir "LICENSE.txt") -Force
Copy-Item "c:\Dev\tSIP\docs\INSTALL_README.md" -Destination (Join-Path $stageDir "README.md") -Force
Copy-Item "c:\Dev\tSIP\docs\THIRD_PARTY_NOTICES.txt" -Destination (Join-Path $stageDir "THIRD_PARTY_NOTICES.txt") -Force

# Verify required OpenSSL & WinAppSDK files are present
foreach ($req in @("tsip_winui.exe", "resources.pri", "libssl-4-x64.dll", "libcrypto-4-x64.dll", "Microsoft.WindowsAppRuntime.dll", "Microsoft.ui.xaml.dll", "Assets\cws_logo.ico", "Assets\cws_logo_32.png")) {
    if (-not (Test-Path (Join-Path $stageDir $req))) {
        throw "Missing required portable runtime file: $req"
    }
}

Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal

$exeHash = (Get-FileHash (Join-Path $ReleaseDir "tsip_winui.exe") -Algorithm SHA256).Hash
$zipHash = (Get-FileHash $zipPath -Algorithm SHA256).Hash
Write-Output "PORTABLE_DIR=$stageDir"
Write-Output "PORTABLE_ZIP=$zipPath"
Write-Output "RELEASE_EXE_SHA256=$exeHash"
Write-Output "PORTABLE_ZIP_SHA256=$zipHash"
