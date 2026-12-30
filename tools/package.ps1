#Requires -Version 7.2
# Run at the source root after the Release, SDK, benchmark and film checks.
# Inputs are copied. Existing deliveries are never updated in place.
[CmdletBinding()]
param(
    [string]$ViewerDirectory='out/viewer-ship/Release',
    [string]$SdkDirectory='out/package-sdk',
    [string]$Movie='out/media/Meridian-Flight-v7.mp4',
    [string]$Destination='',
    [switch]$SkipConsumerCheck
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$version=(Select-String -LiteralPath (Join-Path $root 'CMakeLists.txt') -Pattern '^project\(MeridianEngine VERSION ([0-9.]+) LANGUAGES CXX\)').Matches[0].Groups[1].Value
if ($version -notmatch '^\d+\.\d+\.\d+$') {throw 'Unknown engine version'}
if (!$Destination) {$Destination="release/$version"}
function Get-ReleasePath([string]$Relative) {
    return [IO.Path]::GetFullPath($Relative,$root)
}
$viewer=Get-ReleasePath $ViewerDirectory
$sdk=Get-ReleasePath $SdkDirectory
$moviePath=Get-ReleasePath $Movie
$stage=Get-ReleasePath $Destination
if (Test-Path -LiteralPath $stage) {throw "Select a new publishing directory ($stage)"}
function Assert-PlainFile([string]$File) {
    $item=Get-Item -LiteralPath $File -Force
    if ($item.PSIsContainer -or $item.Length -le 0 -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Not a plain, non-empty file ($File)"
    }
}
function Copy-ReleaseFile([string]$File,[string]$Local) {
    Assert-PlainFile $File
    $dest=Join-Path $stage $Local
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest)) | Out-Null
    [IO.File]::Copy($File,$dest,$false)
}
foreach ($file in @('meridian_viewer.exe','coast.atlas')) { Assert-PlainFile (Join-Path $viewer $file) }
$info=[Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $viewer 'meridian_viewer.exe'))
if ($info.ProductName -cne 'Meridian Engine' -or $info.ProductVersion -cne $version -or
    $info.FileVersion -cne $version -or $info.IsDebug) {throw 'Mismatched viewer version or configuration'}
foreach ($lib in @('core','planet','pixels','d3d11')) {
    foreach ($postfix in @('','d')) {Assert-PlainFile (Join-Path $sdk "lib/meridian_$lib$postfix.lib")}
}
Assert-PlainFile $moviePath
& node (Join-Path $PSScriptRoot 'check-boundaries.cjs') $sdk
if ($LASTEXITCODE) {throw 'Module boundary verification failed'}
& node (Join-Path $PSScriptRoot 'check-atlas.cjs') (Join-Path $viewer 'coast.atlas')
if ($LASTEXITCODE) {throw 'Atlas verification failed'}
& node (Join-Path $PSScriptRoot 'check-results.cjs') (Join-Path $root 'docs/benchmarks')
if ($LASTEXITCODE) {throw 'Benchmark verification failed'}
& node (Join-Path $PSScriptRoot 'check-ss.cjs') (Join-Path $root 'docs/benchmarks/SS/raw') | Select-Object -Last 1
if ($LASTEXITCODE) {throw 'SS benchmark verification failed'}
& node (Join-Path $PSScriptRoot 'check-interop.cjs') (Join-Path $root 'docs/benchmarks')
if ($LASTEXITCODE) {throw 'Cross-build archive verification failed'}
& node (Join-Path $PSScriptRoot 'check-restart.cjs') (Join-Path $root 'docs/benchmarks')
if ($LASTEXITCODE) {throw 'Service restart verification failed'}
& node (Join-Path $PSScriptRoot 'check-revisit.cjs') (Join-Path $root 'docs/benchmarks')
if ($LASTEXITCODE) {throw 'Annual replay verification failed'}
& node (Join-Path $PSScriptRoot 'check-film.cjs') $moviePath
if ($LASTEXITCODE) {throw 'Film verification failed'}
$fixture=Join-Path $root 'labs/fixtures/coast.atlas'
if ((Get-FileHash -LiteralPath (Join-Path $viewer 'coast.atlas')).Hash -ne (Get-FileHash -LiteralPath $fixture).Hash) {
    throw 'Stale viewer atlas'
}
# An application must actually link and run with each runtime variant.
# Do this before creating the destination so failures leave it available.
if (!$SkipConsumerCheck) {
    $consumerCheck=Join-Path $root ('out/sdk-check-'+[Guid]::NewGuid().ToString('N'))
    & (Join-Path $PSScriptRoot 'check-sdk.ps1') -SdkDirectory $sdk -OutputDir $consumerCheck
}
# Collect the finite set of sources before creating the destination.
$sourceFiles=[Collections.Generic.List[string]]::new()
foreach ($item in @('.gitignore','.gitattributes','README.md','ARCHITECTURE.md','CMakeLists.txt')) { $sourceFiles.Add($item) }
$include=[ordered]@{
    include=@('.hpp')
    src=@('.cpp','.hpp')
    tests=@('.cpp','.hpp','.cmake')
    labs=@('.cpp','.hpp','.atlas','.cjs','.srt','.ffmeta','.manifest')
    examples=@('.cpp','.hpp','.txt')
    cmake=@('.in','.cmake')
    shaders=@('.hlsl')
    docs=@('.md','.png','.txt','.json','.svg','.sslog')
    tools=@('.cjs','.ps1','.html','.css','.js','.md','.sh')
}
foreach ($folder in $include.Keys) {
    foreach ($item in Get-ChildItem -LiteralPath (Join-Path $root $folder) -Recurse -File) {
        if ($item.Extension -notin $include[$folder]) {throw "Review unexpected source asset ($($item.Name))"}
        $relative=[IO.Path]::GetRelativePath($root,$item.FullName).Replace('\','/')
        if ($relative -match '(^|/)(out|build|release|node_modules|\.git|\.vs)(/|$)') {throw "Unexpected generated folder ($relative)"}
        $sourceFiles.Add($relative)
    }
}
$installed=Get-ChildItem -LiteralPath $sdk -File -Recurse
foreach ($file in $installed) {
    $path=[IO.Path]::GetRelativePath($sdk,$file.FullName).Replace('\','/')
    if ($path -notmatch '^include/meridian/(?:detail/)?[a-z0-9_]+\.hpp$|^lib/meridian_(core|planet|pixels|d3d11)d?\.lib$|^lib/cmake/MeridianEngine/Meridian[\w-]+\.cmake$') {
        throw "Unexpected installation file ($path)"
    }
    if ($file.Extension -eq '.hpp') {
        $source=Get-FileHash -LiteralPath (Join-Path $root $path)
        if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne $source.Hash) {throw "Header differs ($path)"}
    }
}
if (@($sourceFiles | Where-Object { $_.StartsWith('include/') }).Count -ne @($installed | Where-Object { $_.Extension -eq '.hpp' }).Count) {
    throw 'Missing public header in SDK'
}
New-Item -ItemType Directory -Path $stage | Out-Null
foreach ($path in $sourceFiles) {Copy-ReleaseFile (Join-Path $root $path) ('source/'+$path)}
foreach ($file in $installed) {Copy-ReleaseFile $file.FullName ('sdk/'+[IO.Path]::GetRelativePath($sdk,$file.FullName))}
foreach ($file in @('meridian_viewer.exe','coast.atlas')) {Copy-ReleaseFile (Join-Path $viewer $file) ('viewer/'+$file)}
Copy-ReleaseFile $moviePath 'Meridian-Flight.mp4'
Copy-ReleaseFile (Join-Path $root 'labs/film.srt') 'Meridian-Flight.zh.srt'
$intro=Get-Content -LiteralPath (Join-Path $PSScriptRoot 'web/viewer.md') -Raw -Encoding utf8
Set-Content -LiteralPath (Join-Path $stage 'viewer/README.txt') -Value ($intro.Replace('@@VERSION@@',$version)) -Encoding utf8BOM
$converted=[ordered]@{}
foreach ($path in $sourceFiles) {
    if ($path.EndsWith('.md') -and !$path.StartsWith('tools/')) {
        $file=Join-Path $root $path
        $converted[$path]=(ConvertFrom-Markdown -InputObject ([IO.File]::ReadAllText($file))).Html
    }
}
$former=$OutputEncoding
try {
    $OutputEncoding=[Text.UTF8Encoding]::new($false)
    $converted | ConvertTo-Json -Depth 5 -Compress | & node (Join-Path $PSScriptRoot 'guide.cjs') $stage $version
    if ($LASTEXITCODE) {throw 'Cannot build the offline manual'}
} finally { $OutputEncoding=$former }
$archives=[ordered]@{
    viewer="Meridian-Viewer-$version-Win64.zip"
    sdk="Meridian-SDK-$version-MSVC-x64.zip"
    source="Meridian-Source-$version.zip"
}
foreach ($dir in $archives.Keys) {
    $destinationZip=Join-Path $stage $archives[$dir]
    [IO.Compression.ZipFile]::CreateFromDirectory((Join-Path $stage $dir),$destinationZip,
        [IO.Compression.CompressionLevel]::Optimal,$true,[Text.Encoding]::UTF8)
    Write-Output "$dir bytes=$((Get-Item -LiteralPath $destinationZip).Length)"
}
& (Join-Path $PSScriptRoot 'check-zips.ps1') -Package $stage
& node (Join-Path $PSScriptRoot 'verify-package.cjs') $stage --seal
if ($LASTEXITCODE) {throw 'Package verification failed'}
& node (Join-Path $stage 'source/tools/verify-package.cjs') $stage
if ($LASTEXITCODE) {throw 'Relocated verification failed'}
Write-Output "Package verified in $stage"
