# Builds simrun and runs every test.   ./build.ps1 [-Preset windows-release|windows-asan] [-Clean] [-Suite combat] [-Jobs 8]
param([ValidateSet('windows-release', 'windows-asan')][string]$Preset = 'windows-release', [switch]$Clean, [string]$Suite,
      [int]$Jobs = [Environment]::ProcessorCount)
$ErrorActionPreference = 'Stop'

# The compiler only works inside Visual Studio's environment, so load it.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ tools not found.' }
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>&1 && set" | ForEach-Object {
  if ($_ -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2]) }
}

# MSVC cannot handle very long paths, so deep project folders build in ~\.simrun-build instead.
$root = if ($PSScriptRoot.Length -gt 110) { "$HOME\.simrun-build" } else { "$PSScriptRoot\build" }
$dir = "$root\$Preset"
if ($Clean -and (Test-Path "$dir\CMakeCache.txt")) { Remove-Item -Recurse -Force $dir }

$extra = @()
if ($Preset -eq 'windows-asan') {
  $clang = "$env:ProgramFiles\LLVM\bin\clang-cl.exe"
  if (-not (Test-Path $clang)) { throw "The sanitizer build needs LLVM's clang-cl at $clang" }
  $extra = "-DCMAKE_C_COMPILER=$clang", "-DCMAKE_CXX_COMPILER=$clang"
}
Push-Location $PSScriptRoot
try {
  cmake --preset $Preset -B $dir @extra --log-level=WARNING; if ($LASTEXITCODE) { exit $LASTEXITCODE }
  cmake --build $dir -j $Jobs -- --quiet; if ($LASTEXITCODE) { exit $LASTEXITCODE }
  $filter = if ($Suite) { '-R', "^$Suite$" } else { @() }
  ctest --test-dir $dir --output-on-failure -j ([math]::Max(1, $Jobs / 2)) @filter; if ($LASTEXITCODE) { exit $LASTEXITCODE }
  "Built: $dir\simrun.exe"
} finally { Pop-Location }
