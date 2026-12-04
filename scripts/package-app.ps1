<#
.SYNOPSIS
Creates an application update ZIP containing only the EXE, core.dll and plugin DLLs.
.DESCRIPTION
Uses the current CMake build directory, or finds the built application under the project's build directory.
Use -SourceDir to select a specific build when more than one is available.
.EXAMPLE
./scripts/package-app.ps1
.EXAMPLE
./scripts/package-app.ps1 -SourceDir ./build/Desktop_Qt_6_7_3_MSVC2022_64bit_Release -OutputDir ./dist
#>
[CmdletBinding()]
param(
    [string]$SourceDir,
    [string]$OutputDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSScriptRoot
$exeName = 'POWERCHINA-GEOCAE.exe'

function Test-AppBuildDirectory {
    param([string]$Path)

    $cachePath = Join-Path $Path 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $Path $exeName) -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $Path 'core.dll') -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $Path 'plugins') -PathType Container)) {
        return $false
    }

    $sourceRoot = $null
    $binaryRoot = $null
    switch -Regex (Get-Content -LiteralPath $cachePath -Encoding UTF8) {
        '^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$' { $sourceRoot = [System.IO.Path]::GetFullPath($Matches[1]) }
        '^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$' { $binaryRoot = [System.IO.Path]::GetFullPath($Matches[1]) }
    }
    return $sourceRoot -eq $projectRoot -and $binaryRoot -eq $Path
}

if ([string]::IsNullOrWhiteSpace($SourceDir)) {
    $workingDirectories = @((Get-Location).ProviderPath, [System.Environment]::CurrentDirectory)
    $SourceDir = $workingDirectories | Select-Object -Unique |
        Where-Object { Test-AppBuildDirectory $_ } | Select-Object -First 1
    if ([string]::IsNullOrWhiteSpace($SourceDir)) {
        $buildRoot = Join-Path $projectRoot 'build'
        $candidates = @()
        if (Test-Path -LiteralPath $buildRoot -PathType Container) {
            $candidates = @($buildRoot) + @(Get-ChildItem -LiteralPath $buildRoot -Directory |
                ForEach-Object { $_.FullName })
            $candidates = @($candidates | Where-Object { Test-AppBuildDirectory $_ })
        }
        if ($candidates.Count -eq 0) {
            throw "No built application found under '$buildRoot'. Build the application or pass -SourceDir with its CMake build directory."
        }
        if ($candidates.Count -gt 1) {
            throw "Multiple build directories found. Run this script from the intended build directory or pass -SourceDir.`n$($candidates -join "`n")"
        }
        $SourceDir = $candidates[0]
    }
}
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $projectRoot 'dist'
}

$sourcePath = (Resolve-Path -LiteralPath $SourceDir).ProviderPath
$pluginPath = Join-Path $sourcePath 'plugins'
$files = @()

foreach ($name in @($exeName, 'core.dll')) {
    $path = Join-Path $sourcePath $name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required file is missing: $path"
    }
    $files += [pscustomobject]@{ Path = $path; Entry = $name }
}

if (-not (Test-Path -LiteralPath $pluginPath -PathType Container)) {
    throw "Plugin directory is missing: $pluginPath"
}
$plugins = @(Get-ChildItem -LiteralPath $pluginPath -Filter '*.dll' -File -Recurse | Sort-Object FullName)
if ($plugins.Count -eq 0) {
    throw "No plugin DLLs found in: $pluginPath"
}
foreach ($plugin in $plugins) {
    $relative = $plugin.FullName.Substring($pluginPath.Length).TrimStart([char]'\', [char]'/')
    $files += [pscustomobject]@{
        Path = $plugin.FullName
        Entry = 'plugins/' + $relative.Replace([char]'\', [char]'/')
    }
}

[void][System.IO.Directory]::CreateDirectory($OutputDir)
$outputPath = (Resolve-Path -LiteralPath $OutputDir).ProviderPath
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$archivePath = Join-Path $outputPath "POWERCHINA-GEOCAE_update_$stamp.zip"

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$stream = $null
$archive = $null
$created = $false
try {
    # CreateNew preserves existing packages, including a same-name archive.
    $stream = [System.IO.File]::Open($archivePath, [System.IO.FileMode]::CreateNew)
    $created = $true
    $archive = [System.IO.Compression.ZipArchive]::new($stream, [System.IO.Compression.ZipArchiveMode]::Create)
    foreach ($file in $files) {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive, $file.Path, $file.Entry, [System.IO.Compression.CompressionLevel]::Optimal)
    }
    $archive.Dispose()
    $archive = $null
    $stream.Dispose()
    $stream = $null
}
catch {
    if ($null -ne $archive) { $archive.Dispose(); $archive = $null }
    if ($null -ne $stream) { $stream.Dispose(); $stream = $null }
    if ($created) { Remove-Item -LiteralPath $archivePath -Force }
    throw
}
finally {
    if ($null -ne $archive) { $archive.Dispose() }
    if ($null -ne $stream) { $stream.Dispose() }
}

$sizeMB = (Get-Item -LiteralPath $archivePath).Length / 1MB
Write-Host "Source: $sourcePath"
Write-Host ("Packaged {0} files ({1} plugins), {2:N2} MB" -f $files.Count, $plugins.Count, $sizeMB)
Write-Host "Package: $archivePath"
Write-Host 'Extract into an existing full installation to update the application.'
