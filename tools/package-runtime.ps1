#Requires -Version 7.2
# Build offline Review and SDK archives. Supplying the separate Release
# viewer also produces the standalone viewer and source archives.
# No publishing, checkout, download or change to the SDK under test.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Acceptance,
    [Parameter(Mandatory)][string]$Destination,
    [string]$ViewerDirectory=''
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
$engine=(Resolve-Path -LiteralPath "$PSScriptRoot/..").Path
$work=(Resolve-Path -LiteralPath $Acceptance).Path
$parent=Split-Path -Parent $work
$prefix=(Resolve-Path -LiteralPath "$work/relocated sdk").Path
$destinationPath=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
foreach($p in $engine,$work){
    if ($destinationPath.StartsWith($p+'\',[StringComparison]::OrdinalIgnoreCase)) {throw 'Choose a new delivery directory outside the engine and acceptance tree'}
}
if (Test-Path -LiteralPath $destinationPath) {throw 'Destination must be new'}
. "$PSScriptRoot/source-files.ps1"
$files=@(Get-MeridianSourceFiles $engine)
$version='0.5.0'
if (!(Select-String -Path "$engine/CMakeLists.txt" -SimpleMatch 'project(MeridianEngine VERSION 0.5.0 LANGUAGES CXX)')) {throw 'Check the kit version'}
node "$engine/tools/check-boundaries.cjs" $prefix
if ($LASTEXITCODE) {throw 'SDK header or component mismatch'}
node "$engine/tools/check-runtime.cjs" $work --window --rule --diagnostics | Out-Null
if ($LASTEXITCODE) {throw 'Expected the complete -Window -RuleChange run'}
$sealed=Get-Content -LiteralPath "$work/proof/sdk-after.txt"
$installed=@(Get-ChildItem -LiteralPath $prefix -Recurse -File | Sort-Object FullName | ForEach-Object {
    $_.FullName.Substring($prefix.Length)+' '+$_.Length+' '+$_.LastWriteTimeUtc.Ticks+' '+(Get-FileHash -LiteralPath $_.FullName).Hash
})
if (Compare-Object $sealed $installed) {throw 'Installed SDK differs from accepted build'}
if (!(Select-String -Path "$work/proof/consumer.log" -SimpleMatch 'configuration=Debug') -or
    !(Select-String -Path "$work/proof/consumer.log" -SimpleMatch 'configuration=Release')) {throw 'Include -WithDebug and the original examples'}
if (!(Select-String -Path "$parent/tests.txt" -SimpleMatch '100% tests passed, 0 tests failed out of') -or
    !(Select-String -Path "$parent/node.txt" -Pattern '^# fail 0$')) {throw 'Missing the full Windows regression'}
if ($ViewerDirectory) {
    $viewer=(Resolve-Path -LiteralPath $ViewerDirectory).Path
    $info=[Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $viewer 'meridian_viewer.exe'))
    if ($info.ProductName -cne 'Meridian Engine' -or $info.ProductVersion -cne $version -or
        $info.FileVersion -cne $version -or $info.IsDebug) {throw 'Mismatched viewer version or configuration'}
    if ((Get-FileHash "$viewer/coast.atlas").Hash -ne (Get-FileHash "$engine/labs/fixtures/coast.atlas").Hash) {
        throw 'Viewer atlas differs from the source'
    }
    node "$engine/tools/check-atlas.cjs" "$viewer/coast.atlas"
    if ($LASTEXITCODE) {throw 'Viewer atlas'}
}
$release=(New-Item -ItemType Directory -Path $destinationPath).FullName
$review=(New-Item -ItemType Directory -Path "$release/Review").FullName
$evidence=Join-Path $review 'evidence'
$cmakePath=(Get-Command cmake.exe -CommandType Application | Select-Object -First 1).Source
$buildAlias=if (Test-Path -LiteralPath "$work/proof/cmake-build.txt") {
    (Get-Content -Raw -LiteralPath "$work/proof/cmake-build.txt").Trim().Replace('\','/')
}
# The measured binaries can be built in a clean detached worktree.
$buildLine=Select-String -LiteralPath "$parent/configure.txt" -Pattern '^-- Build files have been written to: (.+)$' |
    Select-Object -Last 1
$aliases=[ordered]@{}
if ($buildLine) {
    $measuredBuild=$buildLine.Matches[0].Groups[1].Value
    $aliases[$measuredBuild]='@binary'
    if (Test-Path -LiteralPath "$measuredBuild/CMakeCache.txt") {
        $src=Select-String -LiteralPath "$measuredBuild/CMakeCache.txt" -Pattern '^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$'
        if ($src) {$aliases[$src.Matches[0].Groups[1].Value]='@engine'}
    }
}
function Add-ReviewFile([string]$Origin,[string]$To) {
    $from=Get-Item -LiteralPath $Origin -Force
    if ($from.PSIsContainer -or ($from.Attributes -band [IO.FileAttributes]::ReparsePoint)) {throw "Unexpected file $Origin"}
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($To))
    [IO.File]::Copy($from.FullName,$To,$false)
}
function Add-ReviewTree([string]$From,[string]$To,[string]$Pattern) {
    foreach ($f in Get-ChildItem -LiteralPath $From -Recurse -File -Force) {
        $rel=[IO.Path]::GetRelativePath($From,$f.FullName).Replace('\','/')
        if ($rel -notmatch $Pattern) {throw "Review unexpected file in $From ($rel)"}
        Add-ReviewFile $f.FullName (Join-Path $To $rel)
    }
}
function Export-ReviewLog([string]$Origin,[string]$To) {
    # Runtime input, JSONL traces, hashes, snapshots and timings are copied
    # unmodified. Normalize build and linker logs only.
    $content=[IO.File]::ReadAllText($Origin).Replace('\','/')
    if ($buildAlias) {
        $content=$content.Replace($buildAlias,'@build',[StringComparison]::OrdinalIgnoreCase)
    }
    foreach ($key in $aliases.Keys) {
        $content=$content.Replace($key.Replace('\','/'),$aliases[$key],[StringComparison]::OrdinalIgnoreCase)
    }
    $paths=[ordered]@{
        $cmakePath='@cmake'
        $work='@acceptance'
        $parent='@run'
        $engine='@engine'
        $env:USERPROFILE='@home'
        $env:ProgramData='@programdata'
        $env:ProgramFiles='@programs'
        ${env:ProgramFiles(x86)}='@programs-x86'
        $env:windir='@windows'
    }
    foreach($key in $paths.Keys) {
        $content=$content.Replace($key.Replace('\','/'),$paths[$key],[StringComparison]::OrdinalIgnoreCase)
    }
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($To))
    [IO.File]::WriteAllText($To,$content)
}
foreach($relative in $files) {
    Add-ReviewFile "$engine/$relative" "$review/source/$relative"
    if ($relative.StartsWith('examples/exact_windows/')) {
        Add-ReviewFile "$engine/$relative" "$review/exact_windows/$($relative.Substring('examples/exact_windows/'.Length))"
    }
    if ($relative.StartsWith('examples/runtime_sandbox/')) {
        $appFile=$relative.Substring('examples/runtime_sandbox/'.Length)
        if ((Get-FileHash -LiteralPath "$work/Rivergate/$appFile").Hash -ne
            (Get-FileHash -LiteralPath "$engine/$relative").Hash) {throw "Rebuild the external example ($appFile)"}
        Add-ReviewFile "$work/Rivergate/$appFile" "$review/Rivergate/$appFile"
    }
}
foreach ($key in 'A','B') {
    if ([IO.File]::ReadAllText("$work/relocated/evidence/$key.jsonl").ReplaceLineEndings() -cne
        [IO.File]::ReadAllText("$engine/docs/benchmarks/Temporal/trace-$key.txt").ReplaceLineEndings()) {
        throw "Documented $key trace differs from the tested external example"
    }
}
Add-ReviewTree $prefix "$review/sdk" '^(include/meridian/[\w/]+\.hpp|lib/meridian_(core|pixels|planet|d3d11)d?\.lib|lib/cmake/MeridianEngine/[\w-]+\.cmake)$'
foreach ($tool in 'verify-rule.ps1','verify-windows.ps1','verify-upgrade.ps1') {
    Add-ReviewFile "$engine/tools/$tool" "$review/$tool"
}
node "$review/source/tools/sdk-manual.cjs" $review
if ($LASTEXITCODE) {throw 'The standalone SDK manual has a missing link'}
foreach ($exe in 'rivergate','rivergate_view','river_checks','registration') {
    Add-ReviewFile "$work/relocated/Release/$exe.exe" "$review/bin/$exe.exe"
}
Add-ReviewTree "$work/relocated/Release/inputs" "$review/bin/inputs" '^(A|B|edited)\.txt$'
foreach ($folder in 'relocated/evidence','changed/evidence','window-A','window-B','window-restored') {
    Add-ReviewTree "$work/$folder" "$evidence/$folder" '^(saves/)?[\w -]+\.(jsonl?|png|txt|csv|bin)$'
}
Add-ReviewFile "$work/diagnostics/diagnostics.json" "$evidence/diagnostics/diagnostics.json"
foreach ($txt in 'sdk-before','sdk-after','rule-change','incompatible','boundaries') {
    Add-ReviewFile "$work/proof/$txt.txt" "$evidence/proof/$txt.txt"
}
Add-ReviewFile "$work/proof/verification.json" "$evidence/proof/verification.json"
foreach ($name in 'first-build','relocated','changed') {
    Export-ReviewLog "$work/proof/$name-commands.txt" "$evidence/proof/$name-commands.txt"
    foreach($type in 'configure','build','test') {
        Export-ReviewLog "$work/proof/$name-$type.log" "$evidence/proof/$name-$type.txt"
    }
}
foreach ($name in 'rivergate','rivergate_view') {
    Export-ReviewLog "$work/proof/$name-dependencies.txt" "$evidence/proof/$name-dependencies.txt"
}
Export-ReviewLog "$work/proof/consumer.log" "$evidence/proof/consumer.txt"
foreach ($name in 'configure','tests','node','build','debug-libs') {
    Export-ReviewLog "$parent/$name.txt" "$evidence/proof/windows-$name.txt"
}
foreach ($name in 'ctest-Release','ctest-Debug') {
    Export-ReviewLog "$work/small/$name.txt" "$evidence/proof/small-$name.txt"
}

function Test-ReviewContents([string]$Folder) {
    node "$Folder/source/tools/check-boundaries.cjs" "$Folder/sdk"
    if ($LASTEXITCODE) {throw 'Package boundaries'}
    node "$Folder/source/tools/check-temporal-legacy.cjs"
    if ($LASTEXITCODE) {throw 'Legacy matrices, older save files or data workloads differ'}
    node "$Folder/source/tools/check-temporal-platform.cjs"
    if ($LASTEXITCODE) {throw 'Missing platform, SDK, detector or Viewer evidence'}
    node "$Folder/source/tools/temporal-allocation-trials.cjs" > $null
    if ($LASTEXITCODE) {throw 'Allocation trial validation'}
    node "$Folder/source/tools/check-temporal-repeats.cjs"
    if ($LASTEXITCODE) {throw 'Interactive and daily allocation repeat validation'}
    node "$Folder/source/tools/temporal-charts.cjs" --check "$Folder/source/docs/benchmarks/Temporal"
    if ($LASTEXITCODE) {throw 'Temporal report, measurements or charts differ from the packaged logs'}
    node "$Folder/source/tools/check-runtime.cjs" "$Folder/evidence" --window --rule --diagnostics > "$release/offline.json"
    if ($LASTEXITCODE) {throw 'Packaged trace check'}
    $record=Get-Content "$release/offline.json" -Raw | ConvertFrom-Json
    if ($record.result -ne 'PASS') {throw 'Incomplete offline proof'}
    $where=(New-Item -ItemType Directory -Path "$release/restart").FullName
    $ref=Join-Path $Folder 'evidence/relocated/evidence'
    $app=Join-Path $Folder 'bin/rivergate.exe'
    Push-Location $where
    try {
        & "$Folder/bin/registration.exe"
        if ($LASTEXITCODE) {throw 'Packaged registration'}
        & "$Folder/bin/river_checks.exe" "$Folder/bin/inputs"
        if ($LASTEXITCODE) {throw 'Packaged tests'}
        & $app --load "$ref/S1.bin" --to 60 --lanes 1 --expect B --trace replay.jsonl --save replay.bin > replay.json
        if ($LASTEXITCODE) {throw 'Packaged replay'}
        & $app --compare "$ref/B.jsonl" replay.jsonl --from 8
        if ($LASTEXITCODE -or (Get-FileHash replay.bin).Hash -ne (Get-FileHash "$ref/B.bin").Hash) {throw 'Packaged restart mismatch'}
    } finally {Pop-Location}
}
Test-ReviewContents $review
$pages=[ordered]@{}
foreach ($relative in $files) {
    if ($relative.EndsWith('.md') -and !$relative.StartsWith('tools/')) {
        $pages[$relative]=(ConvertFrom-Markdown -InputObject ([IO.File]::ReadAllText("$review/source/$relative"))).Html
    }
}
# The SDK home is also shipped as README.md at the root of both kits.
$pages['tools/web/sdk.md']=(ConvertFrom-Markdown -InputObject ([IO.File]::ReadAllText("$review/README.md"))).Html
$encoding=$OutputEncoding
try {
    $OutputEncoding=[Text.UTF8Encoding]::new($false)
    $pages | ConvertTo-Json -Depth 5 -Compress | node "$review/source/tools/guide.cjs" $review $version --runtime
    if ($LASTEXITCODE) {throw 'Could not build the offline developer guide'}
} finally {$OutputEncoding=$encoding}
node "$review/source/tools/runtime-tour.cjs" $review
if ($LASTEXITCODE) {throw 'Offline tour failed'}
@'
Meridian Engine 0.5.0 · Windows x64

1. 打开 index.html 查看离线导览。交互程序为 bin/rivergate_view.exe。
   解压到可写目录，需安装 VC++ 2015–2022 x64 运行库。A/B 切换分支，空格播放，
   N 单步，G 往返街道与行星，E 编辑，F5 / F9 存读。
2. 无画面验证无需引擎源码。在本目录用 PowerShell 7 运行
   ./bin/rivergate.exe --load evidence/relocated/evidence/S1.bin --expect B --to 60 --query 5
   if ($LASTEXITCODE) { throw "restart" }
3. 只用 sdk、Rivergate 和 verify-rule.ps1 就可以在另一目录重新构建。
   安装 Visual Studio 2022 C++ x64 工具和 CMake 3.22+ 后运行 ./verify-rule.ps1
   该脚本在临时目录修改生产步数，重编示例并验证存档。不会修改本目录。
4. 有 Node.js 时，可离线重新核对录制数据。
   node source/tools/check-runtime.cjs evidence --window --rule --diagnostics
   if ($LASTEXITCODE) { throw "verification" }
   node source/tools/temporal-charts.cjs --check source/docs/benchmarks/Temporal
   if ($LASTEXITCODE) { throw "temporal validation" }
   node source/tools/temporal-allocation-trials.cjs
   if ($LASTEXITCODE) { throw "allocation trials" }
   node source/tools/check-temporal-repeats.cjs
   if ($LASTEXITCODE) { throw "repeat measurements" }
   node source/tools/check-temporal-legacy.cjs
   if ($LASTEXITCODE) { throw "legacy validation" }
   node source/tools/check-temporal-platform.cjs
   if ($LASTEXITCODE) { throw "platform validation" }
5. 运行 ./verify-windows.ps1，或在 exact_windows/README.md 按步骤构建三个无图形的 C++20 示例。
   第一个例子演示命令截断，第二个验证逐步事件和不同线程数下的存档恢复，第三个演示帧预算与到期交付。
   加上 -WithManual 还会运行由手册代码组成的 manual/client.cpp，检查暂停、存档和回退计数。

6. 如果保留了可信的 0.4.0 SDK 解压目录，可运行
   ./verify-upgrade.ps1 -PreviousKit ../kit-040
   脚本使用两份 SDK 各自附带的 Rivergate，核对 11 个边界的双向恢复。

Rivergate/README.md 说明操作与 CLI。source/docs/RUNTIME.md 说明公共接口。
source/docs/TEMPORAL-REPORT.md 分项报告结果和局限。source/docs/benchmarks/Temporal
保存大规模联动证据。evidence 存放独立沙盒的录制数据。proof 下的构建和链接文本用
@acceptance、@run、@engine、@home 等代替机器目录，@cmake 代表 CMake 程序。归档、事件流、输入和图像未改动。
'@ | Set-Content -LiteralPath "$review/README.txt" -Encoding utf8
function Write-ReviewZip([string]$Name,[string]$Pattern,[string]$Tree=$review,[string]$Prefix='') {
    $path=Join-Path $release $Name
    $digest=[Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    $names=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $archive=[IO.Compression.ZipFile]::Open($path,[IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entry in Get-ChildItem -LiteralPath $Tree -File -Recurse -Force | Sort-Object FullName) {
            $relative=$Prefix+[IO.Path]::GetRelativePath($Tree,$entry.FullName).Replace('\','/')
            if ($relative -cnotmatch $Pattern) {continue}
            if ($relative -notmatch '^[\w .+/-]+$' -or $relative -match '(^|/)\.{1,2}(/|$)' -or
                !$names.Add($relative) -or ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw "Non-portable package entry $relative"
            }
            $digest.Add($relative,(Get-FileHash -LiteralPath $entry.FullName -Algorithm SHA256).Hash)
            $null=[IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$entry.FullName,$relative,[IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {$archive.Dispose()}
    if (!$digest.Count) {throw "Empty $Name"}
    $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $archive=[IO.Compression.ZipFile]::OpenRead($path)
    try {
        foreach ($entry in $archive.Entries) {
            $key=$entry.FullName
            if (!$digest.ContainsKey($key) -or !$seen.Add($key)) {throw "Unexpected archive path $key"}
            $stream=$entry.Open()
            try {$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}
            finally {$stream.Dispose()}
            if ($hash -cne $digest[$key]) {throw "Archive mismatch $key"}
        }
    } finally {$archive.Dispose()}
    if ($seen.Count -ne $digest.Count) {throw "Missing entries in $Name"}
    $rows=foreach ($item in $digest.GetEnumerator()) {"$($item.Value)  $($item.Key)"}
    $rows | Set-Content -LiteralPath "$path.files.sha256" -Encoding utf8
    "$((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash)  $Name" | Add-Content -LiteralPath "$release/SHA256SUMS.txt" -Encoding utf8
    "zip=$Name entries=$($digest.Count) bytes=$((Get-Item -LiteralPath $path).Length) verified=1"
}
Write-ReviewZip "Meridian-SDK-$version-MSVC-x64.zip" '^(sdk/|Rivergate/|exact_windows/|manual/|api/|README\.md$|verify-(rule|windows|upgrade)\.ps1$)'
Write-ReviewZip "Meridian-Review-$version-Win64.zip" '^'
if ($ViewerDirectory) {
    $standalone=Join-Path $release 'viewer'
    foreach ($name in 'meridian_viewer.exe','coast.atlas') {
        Add-ReviewFile "$viewer/$name" "$standalone/$name"
    }
    $intro=Get-Content -LiteralPath "$engine/tools/web/viewer.md" -Raw -Encoding utf8
    Set-Content -LiteralPath "$standalone/README.txt" -Value ($intro.Replace('@@VERSION@@',$version)) -Encoding utf8BOM
    Write-ReviewZip "Meridian-Source-$version.zip" '^source/'
    Write-ReviewZip "Meridian-Viewer-$version-Win64.zip" '^viewer/' $standalone 'viewer/'
}
"folder=$release result=PASS"
