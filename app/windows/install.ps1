# Adds QuasiVol Studio to the Start menu of this user and opens .quasi files with it.
#   powershell -ExecutionPolicy Bypass -File install.ps1
#   powershell -ExecutionPolicy Bypass -File install.ps1 -Remove
param([switch]$Remove)
$ErrorActionPreference = "Stop"
$target = Join-Path $env:LOCALAPPDATA "Programs\QuasiVol Studio"
$link = Join-Path ([Environment]::GetFolderPath("Programs")) "QuasiVol Studio.lnk"
$classes = "HKCU:\Software\Classes"
if ($Remove) {
  foreach ($p in $target, $link, "$classes\QuasiVolStudio.Project", "$classes\.quasi") { if (Test-Path $p) { Remove-Item $p -Recurse -Force } }
  Write-Host "Removed. Your projects and settings are still there."
  exit
}
if ($PSScriptRoot -ne $target) {
  if (Test-Path $target) { Remove-Item $target -Recurse -Force }
  Copy-Item $PSScriptRoot $target -Recurse
}
$exe = Join-Path $target "QuasiVol Studio.exe"
$shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
$shortcut.TargetPath = $exe
$shortcut.WorkingDirectory = $target
$shortcut.Save()
New-Item "$classes\.quasi" -Force -Value "QuasiVolStudio.Project" | Out-Null
New-Item "$classes\QuasiVolStudio.Project" -Force -Value "QuasiVol project" | Out-Null
New-Item "$classes\QuasiVolStudio.Project\DefaultIcon" -Force -Value "`"$exe`",0" | Out-Null
New-Item "$classes\QuasiVolStudio.Project\shell\open\command" -Force -Value "`"$exe`" `"%1`"" | Out-Null
Write-Host "Installed. QuasiVol Studio is in the Start menu."
