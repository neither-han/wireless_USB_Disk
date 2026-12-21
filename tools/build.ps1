$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot -Parent)
$env:PYTHONUTF8='1'
if (!(Test-Path "$env:IDF_PATH/tools/idf.py")) {throw 'Activate ESP-IDF v6.1.1 first.'}
python "$env:IDF_PATH/tools/idf.py" build size
if ($LASTEXITCODE) {throw 'Build failed'}
python tools/verify_build.py build
if ($LASTEXITCODE) {throw 'Checks failed'}
