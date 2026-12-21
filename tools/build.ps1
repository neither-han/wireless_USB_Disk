param([ValidateSet('default','n16','mini')][string]$Board='default')
$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot -Parent)
$env:PYTHONUTF8='1'
$env:IDF_TARGET='esp32s3'
if (!(Test-Path "$env:IDF_PATH/tools/idf.py")) {throw 'Activate ESP-IDF v6.1.1 first.'}
$arguments=@('-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.base.defaults')
if ($Board -ne 'default') {
    $dir="build-$Board"
    New-Item -Type Directory -Force $dir | Out-Null
    $arguments=@('-B',$dir,'-D',"SDKCONFIG=$((Get-Location).Path)/$dir/sdkconfig",'-D',"SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.$Board.defaults")
}
python "$env:IDF_PATH/tools/idf.py" @arguments build
if ($LASTEXITCODE) { throw 'Build failed' }
python "$env:IDF_PATH/tools/idf.py" @arguments size size-components
if ($LASTEXITCODE) { throw 'Size analysis failed' }
