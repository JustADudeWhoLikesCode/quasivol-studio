# Builds QuasiVol Studio on Windows with Clang, CMake and Ninja.
#   winget install LLVM.LLVM Kitware.CMake Ninja-build.Ninja Microsoft.VisualStudio.2022.BuildTools
#   .\build.ps1              build\quasivol.exe
#   .\build.ps1 -Package     also dist\quasivol-studio and a .zip to share
#   .\build.ps1 -Test        also run the checks (needs Python)
param([switch]$Package, [switch]$Test, [switch]$Native)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
function Run { $exe = $args[0]; $rest = @($args | Select-Object -Skip 1); & $exe @rest; if ($LASTEXITCODE -ne 0) { throw "$exe failed" } }

Run cmake -S . -B build\cmake -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release "-DNATIVE=$(if ($Native) { 'ON' } else { 'OFF' })"
Run ninja -C build\cmake -k 0
Copy-Item build\cmake\quasivol.exe, "build\cmake\QuasiVol Studio.exe" build -Force
Write-Host "Built build\quasivol.exe"

if ($Test) { Run python tests\run.py }
if ($Package) {
  $version = [regex]::Match((Get-Content engine\version.h -Raw), 'kVersion = "(.*?)"').Groups[1].Value
  $d = "dist\quasivol-studio"
  if (Test-Path $d) { Remove-Item $d -Recurse -Force }
  New-Item $d, "$d\shaders", "$d\docs" -ItemType Directory -Force | Out-Null
  Copy-Item ui, kernels, integrations, examples $d -Recurse
  Copy-Item engine\render\shaders\* "$d\shaders"
  Copy-Item docs\*.md "$d\docs"
  Copy-Item build\quasivol.exe, "build\QuasiVol Studio.exe", LICENSE, THIRD_PARTY.md, README.md, app\windows\install.ps1 $d
  Get-ChildItem $d -Recurse -Directory -Filter __pycache__ | Remove-Item -Recurse -Force
  Compress-Archive $d "dist\quasivol-studio-$version-windows-x64.zip" -Force
  Write-Host "Built $d and its .zip"
}
