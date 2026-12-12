<#
.SYNOPSIS
  Builds and runs the test suite.

.EXAMPLE
  ./scripts/test.ps1                 # Debug: CRT debug-heap leak checks
  ./scripts/test.ps1 -Asan           # Debug + AddressSanitizer
  ./scripts/test.ps1 -Config Release
  ./scripts/test.ps1 -Label unit     # only tests labelled "unit"
#>
[CmdletBinding()]
param(
  [ValidateSet('Debug', 'Release')]
  [string]$Config = 'Debug',
  [switch]$Asan,
  [string]$Label
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$configurePreset = if ($Asan) { 'msvc-asan' } else { 'msvc' }
$preset = if ($Asan) { 'asan' } else { $Config.ToLower() }

Push-Location $root
try {
  cmake --preset $configurePreset | Out-Null
  if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
  cmake --build --preset $preset
  if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
  $ctestArgs = @('--preset', $preset)
  if ($Label) { $ctestArgs += @('-L', $Label) }
  ctest @ctestArgs
  exit $LASTEXITCODE
} finally {
  Pop-Location
}
