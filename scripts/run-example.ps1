<#
.SYNOPSIS
  Builds and launches an example from examples/<Name>.

.DESCRIPTION
  Any folder under examples/ with a main.c (or its own CMakeLists.txt) is an
  example. This script configures the CMake preset if needed, builds only that
  example, and runs it from its own folder so it finds its HTML/CSS files.

.EXAMPLE
  ./scripts/run-example.ps1 -List
  ./scripts/run-example.ps1 -Name clear_window
  ./scripts/run-example.ps1 -Name clear_window -Config Release
  ./scripts/run-example.ps1 -Name clear_window -Asan
#>
[CmdletBinding()]
param(
  [Parameter(Position = 0)]
  [string]$Name,
  [ValidateSet('Debug', 'Release')]
  [string]$Config = 'Debug',
  [switch]$Asan,
  [switch]$List,
  [switch]$NoBuild,
  [Parameter(ValueFromRemainingArguments = $true)]
  [string[]]$ExampleArgs
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$examplesDir = Join-Path $root 'examples'

function Get-Examples {
  Get-ChildItem -Path $examplesDir -Directory | Where-Object {
    (Test-Path (Join-Path $_.FullName 'main.c')) -or
    (Test-Path (Join-Path $_.FullName 'CMakeLists.txt'))
  } | ForEach-Object { $_.Name } | Sort-Object
}

$available = @(Get-Examples)
if ($List -or -not $Name) {
  Write-Host 'Available examples:'
  $available | ForEach-Object { Write-Host "  $_" }
  if ($List) { exit 0 }
  Write-Host 'Usage: ./scripts/run-example.ps1 -Name <example>'
  exit 1
}
if ($available -notcontains $Name) {
  Write-Error "Unknown example '$Name'. Available: $($available -join ', ')"
}
if ($Asan -and $Config -ne 'Debug') {
  Write-Error '-Asan is only available with -Config Debug.'
}

$configurePreset = if ($Asan) { 'msvc-asan' } else { 'msvc' }
$buildPreset = if ($Asan) { 'asan' } else { $Config.ToLower() }
$buildDir = Join-Path $root "build/$configurePreset"

Push-Location $root
try {
  if (-not $NoBuild) {
    # Re-running configure picks up newly added example folders.
    cmake --preset $configurePreset | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
    cmake --build --preset $buildPreset --target "example_$Name"
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
  }
} finally {
  Pop-Location
}

$exe = Join-Path $buildDir "examples/$Config/$Name.exe"
if (-not (Test-Path $exe)) { Write-Error "Executable not found: $exe" }

Push-Location (Join-Path $examplesDir $Name)
try {
  & $exe @ExampleArgs
  $code = $LASTEXITCODE
} finally {
  Pop-Location
}
exit $code
