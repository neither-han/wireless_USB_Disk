$ErrorActionPreference='Stop'
$ff=Join-Path $env:IDF_PATH 'components/fatfs/src'
if (!(Test-Path "$ff/ff.c")) { throw 'Set IDF_PATH to ESP-IDF 6.1.1' }
New-Item -ItemType Directory -Force build-host | Out-Null
gcc -std=c17 -O2  -Wall -Wno-deprecated-declarations -include tests/hostcfg.h -Imain "-I$ff" tests/host.c main/policy.c main/config.c main/volume.c main/files.c "$ff/ff.c" "$ff/ffunicode.c" -lcrypto -o build-host/storage.exe
if ($LASTEXITCODE) { throw 'Host build failed' }

& ./build-host/storage.exe
if ($LASTEXITCODE) {throw "Storage tests failed"}
