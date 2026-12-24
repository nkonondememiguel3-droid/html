<#
.SYNOPSIS
  Builds and launches an example from examples/<Name>.

.DESCRIPTION
  Any folder under examples/ with a main.c, an app.c (or its own CMakeLists.txt) is an
  example. This script configures the CMake preset if needed, builds only that
  example, and runs it from its own folder so it finds its HTML/CSS files.

  A folder with a Main.java is a Java example: it uses htmlui.dll through
  Java's Foreign Function & Memory API. The script builds the DLL, finds a
  JDK 22 or newer (JAVA_HOME, then the usual install folders) and runs
  Main.java with the source launcher.

.EXAMPLE
  ./scripts/run-example.ps1 -List
  ./scripts/run-example.ps1 -Name clear_window
  ./scripts/run-example.ps1 -Name clear_window -Config Release
  ./scripts/run-example.ps1 -Name clear_window -Asan
  ./scripts/run-example.ps1 java_notes --selftest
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
    (Test-Path (Join-Path $_.FullName 'app.c')) -or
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

# The java.exe of the newest JDK >= $Min, or $null.
function Find-Jdk([int]$Min = 22) {
  $dirs = @()
  if ($env:JAVA_HOME) { $dirs += $env:JAVA_HOME }
  foreach ($root in 'C:\Program Files\Java', 'C:\Program Files\Eclipse Adoptium',
                    'C:\Program Files\Microsoft', 'C:\Program Files\Zulu') {
    if (Test-Path $root) {
      $dirs += Get-ChildItem -Path $root -Directory -Filter 'jdk*' |
        ForEach-Object { $_.FullName }
    }
  }
  $best = $null; $bestMajor = 0
  foreach ($d in $dirs) {
    $release = Join-Path $d 'release'
    $java = Join-Path $d 'bin\java.exe'
    if (-not (Test-Path $release) -or -not (Test-Path $java)) { continue }
    $line = Select-String -Path $release -Pattern '^JAVA_VERSION="(\d+)' | Select-Object -First 1
    if ($line) {
      $major = [int]$line.Matches[0].Groups[1].Value
      if ($major -ge $Min -and $major -gt $bestMajor) { $best = $java; $bestMajor = $major }
    }
  }
  return $best
}

$isJava = Test-Path (Join-Path $examplesDir "$Name/Main.java")
if ($isJava -and $Asan) {
  Write-Error 'Java examples cannot use -Asan: a JVM cannot load an ASan DLL.'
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

Push-Location (Join-Path $examplesDir $Name)
try {
  if ($isJava) {
    $java = Find-Jdk 22
    if (-not $java) {
      Write-Error 'No JDK 22 or newer found (set JAVA_HOME). The Foreign Function & Memory API is final since JDK 22.'
    }
    $dll = Join-Path $buildDir "bin/$Config/htmlui.dll"
    if (-not (Test-Path $dll)) { Write-Error "Library not found: $dll" }
    & $java --enable-native-access=ALL-UNNAMED "-Dhtmlui.dll=$dll" Main.java @ExampleArgs
  } else {
    $exe = Join-Path $buildDir "examples/$Config/$Name.exe"
    if (-not (Test-Path $exe)) { Write-Error "Executable not found: $exe" }
    & $exe @ExampleArgs
  }
  $code = $LASTEXITCODE
} finally {
  Pop-Location
}
exit $code
