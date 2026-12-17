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

.PARAMETER BootmenuAppDir
    Optional directory containing bootmenu application files (e.g. app.ini,
    launch-kernel.sh) to stage alongside SourceDir into apps\live-kernel\.

.PARAMETER CleanTarget
    When set (and not DryRun), remove existing files inside apps\live-kernel\
    after reparse-point verification and before copying the fresh bundle.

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

    [string]$BootmenuAppDir = '',

    [switch]$CleanTarget,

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

function Assert-SafeStagePathString {
    param(
        [Parameter(Mandatory = $true)]
        [AllowEmptyString()]
        [string]$PathValue,

        [Parameter(Mandatory = $true)]
        [string]$ParameterName,

        [Parameter(Mandatory = $true)]
        [string]$ForbiddenRegex
    )

    if ([string]::IsNullOrWhiteSpace($PathValue)) {
        throw "$ParameterName must not be empty."
    }
    if ($PathValue.IndexOf([char]0) -ge 0) {
        throw "Refused NUL byte in $ParameterName."
    }
    if ($PathValue -match '^(\\\\|//)') {
        throw "Refused UNC path in ${ParameterName}: $PathValue"
    }
    if ($PathValue -match '(^|[\\/])\.\.([\\/]|$)') {
        throw "Refused parent-directory traversal in ${ParameterName}: $PathValue"
    }
    if ($PathValue -imatch $ForbiddenRegex) {
        throw "Refused unsafe flash device reference in ${ParameterName}: $PathValue"
    }
}

function Get-ValidatedStageEntries {
    param(
        [Parameter(Mandatory = $true)]
        [string]$RootPath,

        [Parameter(Mandatory = $true)]
        [string]$ParameterName
    )

    $rawFull = [System.IO.Path]::GetFullPath($RootPath)
    $canonicalRoot = if ($rawFull.Length -gt 3) { $rawFull.TrimEnd('\', '/') } else { $rawFull }
    if (-not (Test-Path -LiteralPath $canonicalRoot -PathType Container)) {
        throw "$ParameterName directory does not exist: $RootPath"
    }

    $cursor = $canonicalRoot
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

    $dirs = @(Get-ChildItem -LiteralPath $canonicalRoot -Directory -Recurse -Force | Sort-Object FullName)
    foreach ($dir in $dirs) {
        Assert-NoReparsePoint -TargetPath $dir.FullName
    }

    $files = @(Get-ChildItem -LiteralPath $canonicalRoot -File -Recurse -Force | Where-Object { $_.Name -ine 'SHA256SUMS.txt' } | Sort-Object FullName)
    if ($files.Count -eq 0) {
        throw "No files found under $ParameterName directory: $canonicalRoot"
    }

    $expectedPrefix = if ($canonicalRoot.EndsWith([System.IO.Path]::DirectorySeparatorChar)) {
        $canonicalRoot
    } else {
        $canonicalRoot + [System.IO.Path]::DirectorySeparatorChar
    }

    $entries = New-Object System.Collections.Generic.List[PSCustomObject]
    foreach ($file in $files) {
        Assert-NoReparsePoint -TargetPath $file.FullName
        $fileFull = [System.IO.Path]::GetFullPath($file.FullName)
        if (-not $fileFull.StartsWith($expectedPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing file outside canonical $ParameterName root: $fileFull"
        }
        $rel = $file.FullName.Substring($canonicalRoot.Length).TrimStart('\', '/')
        $relPosix = $rel -replace '\\', '/'
        $entries.Add([PSCustomObject]@{
            SourceFile = $file
            RelPath    = $rel
            RelPosix   = $relPosix
            Origin     = $ParameterName
        })
    }

    return $entries.ToArray()
}

Assert-SafeStagePathString -PathValue $SourceDir -ParameterName 'SourceDir' -ForbiddenRegex $forbiddenPattern
$hasBootmenuAppDir = -not [string]::IsNullOrEmpty($BootmenuAppDir)
if ($hasBootmenuAppDir) {
    Assert-SafeStagePathString -PathValue $BootmenuAppDir -ParameterName 'BootmenuAppDir' -ForbiddenRegex $forbiddenPattern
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

$sourceEntries = @(Get-ValidatedStageEntries -RootPath $SourceDir -ParameterName 'SourceDir')
$allEntries = New-Object System.Collections.Generic.List[PSCustomObject]
$sourceRelSet = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)

foreach ($entry in $sourceEntries) {
    if (-not $sourceRelSet.Add($entry.RelPosix)) {
        throw "Duplicate relative path in SourceDir: $($entry.RelPosix)"
    }
    $allEntries.Add($entry)
}

if ($hasBootmenuAppDir) {
    $bootmenuEntries = @(Get-ValidatedStageEntries -RootPath $BootmenuAppDir -ParameterName 'BootmenuAppDir')
    $bootmenuRelSet = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $bootmenuEntries) {
        if (-not $bootmenuRelSet.Add($entry.RelPosix)) {
            throw "Duplicate relative path in BootmenuAppDir: $($entry.RelPosix)"
        }
        if ($sourceRelSet.Contains($entry.RelPosix)) {
            throw "Duplicate relative filename '$($entry.RelPosix)' found in both SourceDir and BootmenuAppDir."
        }
        $allEntries.Add($entry)
    }
}

$allEntries.Sort([System.Comparison[PSCustomObject]]{
    param($a, $b)
    [System.String]::CompareOrdinal($a.RelPosix, $b.RelPosix)
})

$targetDir = Join-Path -Path "$deviceId\" -ChildPath 'apps\live-kernel'
$appsDir = Join-Path -Path "$deviceId\" -ChildPath 'apps'
$manifestPath = Join-Path -Path $targetDir -ChildPath 'SHA256SUMS.txt'

foreach ($destPath in @($appsDir, $targetDir)) {
    if (Test-Path -LiteralPath $destPath) {
        Assert-NoReparsePoint -TargetPath $destPath
        if (-not (Test-Path -LiteralPath $destPath -PathType Container)) {
            throw "Refusing non-directory staging path: $destPath"
        }
    }
}

if ($DryRun) {
    Write-Output "[DRY-RUN] Verified removable USB drive $deviceId (FileSystem=$($disk.FileSystem), DriveType=2, BusType=USB)"
    Write-Output "[DRY-RUN] Target staging path: $targetDir"
    if ($CleanTarget) {
        Write-Output "[DRY-RUN] CleanTarget requested: would remove existing files in $targetDir"
    }
    foreach ($entry in $allEntries) {
        $hash = (Get-FileHash -LiteralPath $entry.SourceFile.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-Output "[DRY-RUN] $hash  $($entry.RelPosix)"
    }
    exit 0
}

if ($PSCmdlet.ShouldProcess($targetDir, "Stage $($allEntries.Count) file(s) to removable drive $deviceId")) {
    if ($CleanTarget -and (Test-Path -LiteralPath $targetDir -PathType Container)) {
        $existingDirs = @(Get-ChildItem -LiteralPath $targetDir -Directory -Recurse -Force)
        foreach ($existingDir in $existingDirs) {
            Assert-NoReparsePoint -TargetPath $existingDir.FullName
        }
        $existingFiles = @(Get-ChildItem -LiteralPath $targetDir -File -Recurse -Force)
        foreach ($existingFile in $existingFiles) {
            Assert-NoReparsePoint -TargetPath $existingFile.FullName
        }
        $topChildren = @(Get-ChildItem -LiteralPath $targetDir -Force)
        foreach ($child in $topChildren) {
            Remove-Item -LiteralPath $child.FullName -Recurse -Force
        }
    }

    if (-not (Test-Path -LiteralPath $targetDir -PathType Container)) {
        New-Item -ItemType Directory -Path $targetDir -Force | Out-Null
    }

    $sumLines = New-Object System.Collections.Generic.List[string]
    foreach ($entry in $allEntries) {
        $destFile = Join-Path -Path $targetDir -ChildPath $entry.RelPath
        $destParent = Split-Path -Path $destFile -Parent
        if (-not (Test-Path -LiteralPath $destParent -PathType Container)) {
            New-Item -ItemType Directory -Path $destParent -Force | Out-Null
        }
        $sourceHash = (Get-FileHash -LiteralPath $entry.SourceFile.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        Copy-Item -LiteralPath $entry.SourceFile.FullName -Destination $destFile -Force
        $destHash = (Get-FileHash -LiteralPath $destFile -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($sourceHash -ne $destHash) {
            throw "SHA-256 mismatch after copy for $($entry.RelPosix): source=$sourceHash destination=$destHash"
        }
        $sumLines.Add("$destHash  $($entry.RelPosix)")
    }

    $manifestContent = ($sumLines -join "`n") + "`n"
    $manifestTmp = "$manifestPath.tmp"
    $manifestTmpFs = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($manifestTmp)
    [System.IO.File]::WriteAllText($manifestTmpFs, $manifestContent, [System.Text.UTF8Encoding]::new($false))
    Move-Item -LiteralPath $manifestTmp -Destination $manifestPath -Force
    Write-Output "Staged $($allEntries.Count) file(s) to $targetDir and wrote $manifestPath"
}
