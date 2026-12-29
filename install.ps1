# Builds simrun, runs every test, and copies it to a folder on your user PATH.
#   ./install.ps1 [-To FOLDER] [-Clean]
# Undo: delete simrun.exe from that folder.
param([string]$To = "$HOME\.local\bin", [switch]$Clean, [string]$PathKey = 'Environment')  # PathKey: only for testing
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\build.ps1" -Preset windows-release -Clean:$Clean | Tee-Object -Variable output
if ($LASTEXITCODE) { throw 'Not installed: the build or a test failed.' }
$program = ($output | Select-String '^Built: (.+)$').Matches[0].Groups[1].Value
New-Item -ItemType Directory -Force $To | Out-Null
$To = (Resolve-Path $To).Path
Copy-Item $program "$To\simrun.exe" -Force
"Installed: $To\simrun.exe"

# Reads and writes the raw value, so entries like %USERPROFILE%\bin stay as they are.
$key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($PathKey)
$path = [string]$key.GetValue('Path', '', 'DoNotExpandEnvironmentNames')
$folders = $path -split ';' | Where-Object { $_ } | ForEach-Object { [Environment]::ExpandEnvironmentVariables($_).TrimEnd('\') }
if ($folders -contains $To.TrimEnd('\')) { 'That folder is already on your PATH.' }
else {
  $key.SetValue('Path', (($path.TrimEnd(';'), $To | Where-Object { $_ }) -join ';'), 'ExpandString')
  [Environment]::SetEnvironmentVariable('SIMRUN_INSTALL', $null, 'User')  # tells Windows that the PATH changed
  'Added that folder to your PATH. Open a new terminal to use simrun.'
}
$key.Close()
