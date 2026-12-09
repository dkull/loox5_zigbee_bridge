param(
    [string] $StateFile = '',
    [string] $MeshSource = '0x7FFE',
    [string] $MeshTarget = '',
    [switch] $UpdateSdk,
    [switch] $Pristine,
    [switch] $Diag
)

$ErrorActionPreference = 'Stop'
$looxProject = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$looxOutput = New-Item -ItemType Directory -Force -Path (Join-Path $looxProject 'local/firmware')
$looxImage = 'ghcr.io/nrfconnect/sdk-nrf-toolchain:v3.4.2@sha256:54d1b800cc92602b5206b21a447696982177ac89cdef8c8ca8ef5cab419e0046'
$looxSdkMount = 'type=volume,source=loox5-ncs-3.4.2,target=/ncs'

if (-not $StateFile) {
    $StateFile = Join-Path $looxProject 'local/bench/phase0_state.json'
}

$looxPrepare = @(
    (Join-Path $PSScriptRoot 'prepare_credentials.py'),
    (Resolve-Path -LiteralPath $StateFile).Path,
    (Join-Path $looxOutput.FullName 'private'),
    '--source', $MeshSource
)
if ($MeshTarget) {
    $looxPrepare += @('--target', $MeshTarget)
}
python @looxPrepare
if ($LASTEXITCODE -ne 0) { throw 'Mesh credential preparation failed.' }

if ($UpdateSdk) {
    $looxSetup = @'
set -e
source /opt/toolchain-env.sh
cd /ncs
if [ ! -d .west ]; then
    west init -m https://github.com/nrfconnect/ncs-zigbee --mr v1.4.1 .
fi
west update --narrow -o=--depth=1
'@
    docker run --rm --mount $looxSdkMount --entrypoint /bin/bash $looxImage -c $looxSetup
    if ($LASTEXITCODE -ne 0) { throw 'Nordic SDK setup failed.' }
}

$looxBuild = @'
set -e
source /opt/toolchain-env.sh
cd /ncs
west build --no-sysbuild -p "$LOOX_PRISTINE" -b xiao_ble/nrf52840/sense /source/firmware -d /ncs/build/loox5 -- -DEXTRA_CONF_FILE="$LOOX_EXTRA_CONF" -DLOOX_CREDENTIALS_DIR=/output/private -DLOOX_ZIGBEE_DIR=/ncs/ncs-zigbee
cp /ncs/build/loox5/zephyr/zephyr.uf2 /output/loox5-xiao-sense.uf2
'@
# A new overlay needs a pristine build.
$looxPristine = if ($Pristine) { 'always' } else { 'auto' }
# Always passed, so a cached value clears.
$looxExtraConf = if ($Diag) { '/source/firmware/diag.conf' } else { '' }
$looxSourceMount = "type=bind,source=$looxProject,target=/source,readonly"
$looxOutputMount = "type=bind,source=$($looxOutput.FullName),target=/output"
docker run --rm --network none --mount $looxSdkMount --mount $looxSourceMount --mount $looxOutputMount --env "LOOX_PRISTINE=$looxPristine" --env "LOOX_EXTRA_CONF=$looxExtraConf" --entrypoint /bin/bash $looxImage -c $looxBuild
if ($LASTEXITCODE -ne 0) { throw 'Firmware build failed.' }
"Built $(Join-Path $looxOutput.FullName 'loox5-xiao-sense.uf2')"
