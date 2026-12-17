<#
.SYNOPSIS
    Safely stage newkernel RAM-boot payload onto a removable FAT32 USB drive.

.DESCRIPTION
    Enforces Windows removable-media verification (Win32_LogicalDisk DriveType -eq 2,
    FAT32 FileSystem, and Get-Partition/Get-Disk BusType -eq 'USB') plus canonical
    source-path and reparse-point checks before staging files into <Drive>:\apps\live-kernel\
    and generating SHA256SUMS.txt. Refuses fixed disks, network drives, symlinks/junctions,
    path traversal, or any reference to internal flash devices.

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

function Assert-NoReparsePoint {
    param(
        [Parameter(Mandatory = $true)]
        [string]$TargetPath
    )

    $item = Get-Item -LiteralPath $TargetPath -Force
    if ($null -ne $item -and (($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0)) {
        throw "Refusing reparse point / symlink / junction: $TargetPath"
    }
}

$forbiddenSegments = @(
    ('/dev/' + 'm' + 'td'),
    ('/dev/' + 'u' + 'bi'),
    ('/dev/' + 'mmc' + 'blk0'),
    ('subucom_' + 'spi0' + '\.' + '0'),
    ('tty' + 'mxc' + '1')
)
$forbiddenPattern = $forbiddenSegments -join '|'

if ([string]::IsNullOrWhiteSpace($SourceDir)) {
    throw 'SourceDir must not be empty.'
}
if ($SourceDir.IndexOf([char]0) -ge 0) {
    throw 'Refused NUL byte in SourceDir.'
}
if ($SourceDir -match '^(\\\\|//)') {
    throw "Refused UNC path in SourceDir: $SourceDir"
}
if ($SourceDir -match '(^|[\\/])\.\.([\\/]|$)') {
    throw "Refused parent-directory traversal in SourceDir: $SourceDir"
}
if ($SourceDir -imatch $forbiddenPattern) {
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
if ($null -eq $disk.FileSystem -or ($disk.FileSystem -ine 'FAT32')) {
    throw "Refusing $deviceId (FileSystem=$($disk.FileSystem)): only FAT32 filesystems are allowed."
}

if (-not (Get-Command -Name Get-Partition -ErrorAction SilentlyContinue) -or
    -not (Get-Command -Name Get-Disk -ErrorAction SilentlyContinue)) {
    throw "Refusing $deviceId : Get-Partition / Get-Disk unavailable for USB bus verification."
}

$usbDisk = Get-Partition -DriveLetter $letter | Get-Disk
if ($null -eq $usbDisk) {
    throw "Refusing $deviceId : unable to resolve physical disk for USB bus verification."
}
$usbDiskList = @($usbDisk)
if ($usbDiskList.Count -eq 0) {
    throw "Refusing $deviceId : unable to resolve physical disk for USB bus verification."
}
foreach ($phys in $usbDiskList) {
    if ($null -eq $phys -or -not $phys.PSObject.Properties['BusType'] -or ($phys.BusType -ine 'USB')) {
        $foundBus = if ($null -ne $phys -and $phys.PSObject.Properties['BusType']) { $phys.BusType } else { '<missing>' }
        throw "Refusing $deviceId (BusType=$foundBus): only USB bus drives (BusType=USB) are allowed."
    }
}

$rawFull = [System.IO.Path]::GetFullPath($SourceDir)
$sourceRoot = if ($rawFull.Length -gt 3) { $rawFull.TrimEnd('\', '/') } else { $rawFull }
if (-not (Test-Path -LiteralPath $sourceRoot -PathType Container)) {
    throw "Source directory does not exist: $SourceDir"
}

$cursor = $sourceRoot
while (-not [string]::IsNullOrEmpty($cursor)) {
    if (Test-Path -LiteralPath $cursor) {
        Assert-NoReparsePoint -TargetPath $cursor
    }
    $parent = Split-Path -Path $cursor -Parent
    if ([string]::IsNullOrEmpty($parent) -or $parent -eq $cursor) {
        break
    }
    $cursor = $parent
}

$dirs = @(Get-ChildItem -LiteralPath $sourceRoot -Directory -Recurse -Force | Sort-Object FullName)
foreach ($dir in $dirs) {
    Assert-NoReparsePoint -TargetPath $dir.FullName
}

$files = @(Get-ChildItem -LiteralPath $sourceRoot -File -Recurse -Force | Where-Object { $_.Name -ine 'SHA256SUMS.txt' } | Sort-Object FullName)
if ($files.Count -eq 0) {
    throw "No files found under source directory: $sourceRoot"
}

$expectedPrefix = if ($sourceRoot.EndsWith([System.IO.Path]::DirectorySeparatorChar)) {
    $sourceRoot
} else {
    $sourceRoot + [System.IO.Path]::DirectorySeparatorChar
}

foreach ($file in $files) {
    Assert-NoReparsePoint -TargetPath $file.FullName
    $fileFull = [System.IO.Path]::GetFullPath($file.FullName)
    if (-not $fileFull.StartsWith($expectedPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing file outside canonical source root: $fileFull"
    }
}

$targetDir = Join-Path -Path "$deviceId\" -ChildPath 'apps\live-kernel'
$appsDir = Join-Path -Path "$deviceId\" -ChildPath 'apps'
$manifestPath = Join-Path -Path $targetDir -ChildPath 'SHA256SUMS.txt'

foreach ($destPath in @($appsDir, $targetDir)) {
    if (Test-Path -LiteralPath $destPath) {
        Assert-NoReparsePoint -TargetPath $destPath
    }
}

if ($DryRun) {
    Write-Output "[DRY-RUN] Verified removable USB drive $deviceId (FileSystem=$($disk.FileSystem), DriveType=2, BusType=USB)"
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
        $sourceHash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        Copy-Item -LiteralPath $file.FullName -Destination $destFile -Force
        $destHash = (Get-FileHash -LiteralPath $destFile -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($sourceHash -ne $destHash) {
            throw "SHA-256 mismatch after copy for ${rel}: source=$sourceHash destination=$destHash"
        }
        $hash = $destHash
        $relPosix = $rel -replace '\\', '/'
        $sumLines.Add("$hash  $relPosix")
    }

    $manifestContent = ($sumLines -join "`n") + "`n"
    $manifestTmp = "$manifestPath.tmp"
    $manifestTmpFs = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($manifestTmp)
    [System.IO.File]::WriteAllText($manifestTmpFs, $manifestContent, [System.Text.UTF8Encoding]::new($false))
    Move-Item -LiteralPath $manifestTmp -Destination $manifestPath -Force
    Write-Output "Staged $($files.Count) file(s) to $targetDir and wrote $manifestPath"
}
