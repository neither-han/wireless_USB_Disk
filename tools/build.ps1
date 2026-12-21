param([string]$Output='build-r04')
$ErrorActionPreference='Stop'
if($PSScriptRoot){Set-Location (Split-Path $PSScriptRoot -Parent)}
if($Output -notmatch '^build[-_a-zA-Z0-9]*$'){throw "Invalid output folder"}
$env:PYTHONUTF8='1'
$env:IDF_TARGET='esp32s3'
if (!(Test-Path "$env:IDF_PATH/tools/idf.py")) {throw 'Activate ESP-IDF v6.1.1 first.'}
New-Item -Type Directory -Force $Output | Out-Null
python "$env:IDF_PATH/tools/idf.py" -B $Output -D "SDKCONFIG=$((Get-Location).Path)/$Output/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.mini.defaults" build size
if ($LASTEXITCODE) {throw 'Build failed'}
python tools/verify_build.py $Output
if ($LASTEXITCODE) {throw 'Checks failed'}
