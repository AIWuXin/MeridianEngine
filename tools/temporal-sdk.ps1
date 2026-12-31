# Exercise an actual copy outside the engine checkout and relocated package.
[CmdletBinding()]
param(
    [string]$Build='out/temporal',
    [Parameter(Mandatory)][string]$Destination,
    [switch]$WithDebug
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$Build=(Resolve-Path -LiteralPath $Build).Path
$path=[IO.Path]::GetFullPath($Destination,(Get-Location).Path)
$relative=[IO.Path]::GetRelativePath($root,$path)
if (!$relative.StartsWith('..\') -and ![IO.Path]::IsPathRooted($relative)) {throw 'Use a new directory outside the checkout'}
$out=(New-Item -ItemType Directory -Path $path).FullName
$variants=@('Release')
if ($WithDebug) {$variants+='Debug'}
foreach ($c in $variants) {
    cmake --build $Build --config $c --parallel 8 --target meridian_core meridian_d3d11 *> "$out/$c-library.log"
    if ($LASTEXITCODE) {throw "build $c"}
    cmake --install $Build --prefix "$out/installed" --config $c *> "$out/$c-install.log"
    if ($LASTEXITCODE) {throw "install $c"}
}
Rename-Item -LiteralPath "$out/installed" -NewName '搬迁 SDK'
Copy-Item -LiteralPath "$root/examples/exact_windows" -Destination "$out/client" -Recurse
$config=("$out/搬迁 SDK/lib/cmake/MeridianEngine").Replace('\','/')
cmake -S "$out/client" -B "$out/build" -G 'Visual Studio 17 2022' -A x64 "-DMeridianEngine_DIR:PATH=$config" `
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF *> "$out/configure.log"
if ($LASTEXITCODE -or !(Select-String -LiteralPath "$out/build/CMakeCache.txt" -SimpleMatch "MeridianEngine_DIR:PATH=$config")) {
    throw 'Consumer did not configure against the relocated SDK'
}
foreach ($c in $variants) {
    cmake --build "$out/build" --config $c --parallel 4 *> "$out/$c-build.log"
    if ($LASTEXITCODE) {throw "client $c"}
    ctest --test-dir "$out/build" -C $c --no-tests=error --output-on-failure -V | Tee-Object "$out/$c.txt"
    if ($LASTEXITCODE -or @(Select-String -LiteralPath "$out/$c.txt" -SimpleMatch 'result=PASS').Count -ne 3) {
        throw "client validation $c"
    }
}
