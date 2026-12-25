# Adds QuasiVol Studio to the Start menu of this user and opens .quasi files with it.
#   powershell -ExecutionPolicy Bypass -File install.ps1
#   powershell -ExecutionPolicy Bypass -File install.ps1 -Remove
param([switch]$Remove)
$ErrorActionPreference = "Stop"
$target = Join-Path $env:LOCALAPPDATA "Programs\QuasiVol Studio"
$link = Join-Path ([Environment]::GetFolderPath("Programs")) "QuasiVol Studio.lnk"
$classes = "HKCU:\Software\Classes"
$listed = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\QuasiVolStudio"
# Files of a running program can't be replaced.
if (Get-Process quasivol -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($target + "\") }) {
  Write-Host "QuasiVol Studio is running. Close it, and try again."
  exit 3
}
if ($Remove) {
  foreach ($p in $target, $link, "$classes\QuasiVolStudio.Project", "$classes\.quasi", $listed) { if (Test-Path $p) { Remove-Item $p -Recurse -Force } }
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
# The entry in the list of installed apps, where it can be removed.
New-Item $listed -Force | Out-Null
@{ DisplayName = "QuasiVol Studio"; DisplayVersion = (& (Join-Path $target "quasivol.exe") --version); Publisher = "The QuasiVol Studio project"; DisplayIcon = "$exe,0"; InstallLocation = $target
   UninstallString = "powershell.exe -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$target\install.ps1`" -Remove" }.GetEnumerator() |
  ForEach-Object { New-ItemProperty $listed -Name $_.Key -Value $_.Value -Force | Out-Null }
"NoModify", "NoRepair" | ForEach-Object { New-ItemProperty $listed -Name $_ -Value 1 -PropertyType DWord -Force | Out-Null }
New-ItemProperty $listed -Name EstimatedSize -Value ([int]((Get-ChildItem $target -Recurse -File | Measure-Object Length -Sum).Sum / 1KB)) -PropertyType DWord -Force | Out-Null
Write-Host "Installed. QuasiVol Studio is in the Start menu."
