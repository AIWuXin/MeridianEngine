#Requires -Version 7.2
# Repeat the same late-year interval under the old and a new worker count.
# Each invocation uses a fresh output folder and private scratch archives.
[CmdletBinding()]
param(
    [string]$BinaryDir='out/win64/Release',
    [string]$AnnualLog='docs/benchmarks/Year/year-local.txt',
    [ValidateRange(1,359)][int]$PrefixDays=300,
    [ValidateRange(1,32)][int]$Alternate=8
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
Push-Location -LiteralPath (Join-Path $PSScriptRoot '..')
try {
    $program=(Resolve-Path -LiteralPath (Join-Path $BinaryDir ('meridian_revisit'+$(if($IsWindows){'.exe'}else{''})))).Path
    $annual=(Resolve-Path -LiteralPath $AnnualLog).Path
    $lines=Get-Content -LiteralPath $annual
    if ($lines[0] -cnotmatch '^combined seed=464384013 rows=30000000 cities=4 lanes=4 days=360 reload=1 regions=2 trace=2 workshops=1 prepared=0 local=1 basins=(0|1)( capital=1)? warmup_ticks=0$' -or
        $lines[-1] -notmatch ' result=PASS$' -or $Alternate -eq 4) {throw 'Expected a complete local year and alternate worker count'}
    $layout=if ($lines[0] -match ' capital=1 ') {2} elseif ($lines[0] -match ' basins=1 ') {1} else {0}
    $targets=@(foreach($line in $lines) {
        if ($line -cmatch '^slow_tick=(\d+) ') {[int]$Matches[1]}
    })
    if ($targets.Count -ne 24) {throw 'Incomplete annual sample set'}
    $selected=@($targets | Where-Object { $_ -ge $PrefixDays*6000 } | Sort-Object -Unique)
    if (!$selected.Count) {throw 'Choose an earlier prefix to include a slow sample'}
    $dir=New-Item -ItemType Directory -Path ('out/revisit-'+[Guid]::NewGuid().ToString('N'))
    $log=Join-Path $dir.FullName 'records.txt'
    $options=@(30000000,$layout,360,$PrefixDays,4,$Alternate)+$selected
    Set-Content -LiteralPath (Join-Path $dir.FullName 'command.txt') -Value ("meridian_revisit "+($options -join ' ')) -Encoding utf8
    Write-Output "log=$log"
    Push-Location -LiteralPath $dir.FullName
    try {
        & $program @options | Tee-Object -FilePath $log
        if ($LASTEXITCODE) {throw "Revisit failed ($LASTEXITCODE)"}
    } finally {Pop-Location}
    & node tools/check-revisit.cjs $annual $log
    if ($LASTEXITCODE) {throw 'Revisit verification failed'}
} finally {Pop-Location}
