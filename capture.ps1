# Build l'app puis la lance en mode capture : screenshots multi-angles + log.txt.
# Usage : .\capture.ps1            (chemins Qt/MinGW par defaut, cf. plan.md)
#         .\capture.ps1 -Qt "C:\autre\bin" -Mingw "C:\autre\bin"
param(
  [string]$Qt    = "C:\qt\6.10.0\mingw_64\bin",
  [string]$Mingw = "C:\qt\Tools\mingw1310_64\bin",
  [string]$Out   = "$PSScriptRoot\.capture",
  [string]$Build = "$PSScriptRoot\build"
)

$env:Path = "$Qt;$Mingw;$env:Path"
New-Item -ItemType Directory -Force $Build | Out-Null

Push-Location $Build
& qmake "$PSScriptRoot\fluid3D.pro" -spec win32-g++ "CONFIG+=debug"
& mingw32-make -j8
$code = $LASTEXITCODE
Pop-Location
if ($code -ne 0) { Write-Error "Build echoue (code $code)"; exit 1 }

$exe = Get-ChildItem -Path $Build -Recurse -Filter fluid3D.exe | Select-Object -First 1
if (-not $exe) { Write-Error "fluid3D.exe introuvable sous $Build"; exit 1 }

Remove-Item -Recurse -Force $Out -ErrorAction SilentlyContinue
$env:FLUIDS_CAPTURE_DIR = $Out
Write-Host "Capture : $($exe.FullName) -> $Out"
# Start-Process -Wait : & ne bloque pas sur une app GUI. L'app se ferme seule apres la derniere image.
Start-Process -FilePath $exe.FullName -Wait

Write-Host "`nImages :"
Get-ChildItem $Out -Filter *.png | Select-Object Name, Length
Write-Host "Logs   : $Out\log.txt"
