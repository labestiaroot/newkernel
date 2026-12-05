<#
.SYNOPSIS
    Safely stage newkernel RAM-boot payload onto a removable FAT32 USB drive.

.DESCRIPTION
    Enforces Windows removable-media verification (Win32_LogicalDisk DriveType -eq 2)
    before staging files into <Drive>:\apps\live-kernel\ and generating SHA256SUMS.txt.
    Refuses fixed disks, network drives, or any reference to internal flash devices.

.PARAMETER DriveLetter
    Target removable USB drive letter (e.g. E or E:).

.PARAMETER SourceDir
    Directory containing built payload artifacts to stage.

.PARAMETER DryRun
    Validate target drive and source files without modifying the USB stick.
#>
[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[A-Za-z]:?$')]
    [string]$DriveLetter,

    [Parameter(Mandatory = $true)]
    [string]$SourceDir,

    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$forbiddenPattern = '/dev/mtd|/dev/ubi|/dev/mmcblk0|subucom_spi0\.0|ttymxc1'
if ($SourceDir -match $forbiddenPattern) {
    throw "Refused unsafe flash device reference in SourceDir: $SourceDir"
}

$letter = $DriveLetter.TrimEnd(':').ToUpperInvariant()
$deviceId = "${letter}:"

$disk = Get-CimInstance -ClassName Win32_LogicalDisk -Filter "DeviceID='$deviceId'"
if ($null -eq $disk) {
    throw "Drive $deviceId was not found."
}
if ([int]$disk.DriveType -ne 2) {
    throw "Refusing $deviceId (DriveType=$($disk.DriveType)): only removable USB drives (DriveType=2) are allowed."
}

if (-not (Test-Path -LiteralPath $SourceDir -PathType Container)) {
    throw "Source directory does not exist: $SourceDir"
}

$sourceRoot = (Resolve-Path -LiteralPath $SourceDir).Path
$files = Get-ChildItem -LiteralPath $sourceRoot -File -Recurse | Sort-Object FullName
if ($files.Count -eq 0) {
    throw "No files found under source directory: $sourceRoot"
}

$targetDir = Join-Path -Path "$deviceId\" -ChildPath 'apps\live-kernel'
$manifestPath = Join-Path -Path $targetDir -ChildPath 'SHA256SUMS.txt'

if ($DryRun) {
    Write-Output "[DRY-RUN] Verified removable USB drive $deviceId (FileSystem=$($disk.FileSystem), DriveType=2)"
    Write-Output "[DRY-RUN] Target staging path: $targetDir"
    foreach ($file in $files) {
        $rel = $file.FullName.Substring($sourceRoot.Length).TrimStart('\', '/')
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-Output "[DRY-RUN] $hash  $rel"
    }
    exit 0
}

if ($PSCmdlet.ShouldProcess($targetDir, "Stage $($files.Count) file(s) to removable drive $deviceId")) {
    if (-not (Test-Path -LiteralPath $targetDir -PathType Container)) {
        New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
    }

    $sumLines = New-Object System.Collections.Generic.List[string]
    foreach ($file in $files) {
        $rel = $file.FullName.Substring($sourceRoot.Length).TrimStart('\', '/')
        $destFile = Join-Path -Path $targetDir -ChildPath $rel
        $destParent = Split-Path -Path $destFile -Parent
        if (-not (Test-Path -LiteralPath $destParent -PathType Container)) {
            New-Item -ItemType Directory -Path $destParent -Force | Out-Null
        }
        Copy-Item -LiteralPath $file.FullName -Destination $destFile -Force
        $hash = (Get-FileHash -LiteralPath $destFile -Algorithm SHA256).Hash.ToLowerInvariant()
        $relPosix = $rel -replace '\\', '/'
        $sumLines.Add("$hash  $relPosix")
    }

    $manifestContent = ($sumLines -join "`n") + "`n"
    $manifestTmp = "$manifestPath.tmp"
    [System.IO.File]::WriteAllText($manifestTmp, $manifestContent, [System.Text.UTF8Encoding]::new($false))
    Move-Item -LiteralPath $manifestTmp -Destination $manifestPath -Force
    Write-Output "Staged $($files.Count) file(s) to $targetDir and wrote $manifestPath"
}
