#Requires -Version 7.2
# Run the packaged viewer's built-in interaction checks with a real D3D11
# device. No keyboard injection and no writes beside the executable.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ViewerDirectory,
    [ValidateSet('Local','World','Workshops','Settlements','Basins','Capital','All')]
    [string]$Suite='Local',
    [string]$OutputDir=''
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if (!$IsWindows) {throw 'The native viewer requires Windows'}
$root=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$dir=(Resolve-Path -LiteralPath $ViewerDirectory).Path
$exe=Join-Path $dir 'meridian_viewer.exe'
$atlas=Join-Path $dir 'coast.atlas'
$sourceAtlas=Join-Path $root 'labs/fixtures/coast.atlas'
$version=(Select-String -LiteralPath (Join-Path $root 'CMakeLists.txt') -Pattern '^project\(MeridianEngine VERSION ([0-9.]+) LANGUAGES CXX\)').Matches[0].Groups[1].Value
$info=[Diagnostics.FileVersionInfo]::GetVersionInfo($exe)
if ($info.ProductName -cne 'Meridian Engine' -or $info.ProductVersion -cne $version -or
    $info.FileVersion -cne $version -or $info.IsDebug) {throw 'Use the matching Release viewer'}
if ((Get-FileHash -LiteralPath $atlas).Hash -ne (Get-FileHash -LiteralPath $sourceAtlas).Hash) {
    throw 'Viewer atlas differs from the source fixture'
}
$cases=[ordered]@{
    Local='--smoke'
    World='--smoke-world'
    Workshops='--smoke-workshops'
    Settlements='--smoke-settlements'
    Basins='--smoke-basins'
    Capital='--smoke-capital'
}
if (!$OutputDir) {$OutputDir=Join-Path ([IO.Path]::GetTempPath()) ('meridian-viewer-'+[Guid]::NewGuid().ToString('N'))}
if (Test-Path -LiteralPath $OutputDir) {throw 'Choose a new log directory'}
$logs=(New-Item -ItemType Directory -Path $OutputDir).FullName
Write-Output "logs=$logs"
$report=Join-Path $logs 'results.txt'
"version=$version sha256=$((Get-FileHash -LiteralPath $exe).Hash)" | Tee-Object -FilePath $report
$count=0
foreach ($item in $cases.GetEnumerator()) {
    if ($Suite -ne 'All' -and $item.Key -ne $Suite) {continue}
    $log=Join-Path $logs ($item.Key+'.txt')
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $process=Start-Process -FilePath $exe -ArgumentList $item.Value -WorkingDirectory $logs -WindowStyle Hidden -RedirectStandardError $log -PassThru -Wait
    $timer.Stop()
    "mode=$($item.Key) argument=$($item.Value) exit=$($process.ExitCode) elapsed_ms=$($timer.ElapsedMilliseconds)" |
        Tee-Object -FilePath $report -Append
    if ($process.ExitCode -ne 0) {
        Get-Content -LiteralPath $log -Tail 15
        throw "Viewer test failed ($($item.Key))"
    }
    ++$count
}
if ($count -ne $(if ($Suite -eq 'All') {$cases.Count} else {1})) {throw 'Incomplete viewer run'}
"tests=$count result=PASS" | Tee-Object -FilePath $report -Append
