# Shared, explicit source allowlist for the viewer release and Runtime kit.
function Get-MeridianSourceFiles([string]$Root) {
    $sourceFiles=[Collections.Generic.List[string]]::new()
    foreach ($item in @('.gitignore','.gitattributes','README.md','ARCHITECTURE.md','CMakeLists.txt')) { $sourceFiles.Add($item) }
    $include=[ordered]@{
        include=@('.hpp')
        src=@('.cpp','.hpp')
        tests=@('.cpp','.hpp','.cmake')
        labs=@('.cpp','.hpp','.atlas','.cjs','.srt','.ffmeta','.manifest')
        examples=@('.cpp','.hpp','.txt','.cmake','.md')
        cmake=@('.in','.cmake')
        shaders=@('.hlsl')
        docs=@('.md','.png','.txt','.json','.svg','.sslog','.patch')
        tools=@('.cjs','.ps1','.html','.css','.js','.md','.sh')
    }
    foreach ($folder in $include.Keys) {
        foreach ($item in Get-ChildItem -LiteralPath (Join-Path $Root $folder) -Recurse -File) {
            if ($item.Extension -notin $include[$folder]) {throw "Review unexpected source asset ($($item.Name))"}
            $relative=[IO.Path]::GetRelativePath($Root,$item.FullName).Replace('\','/')
            if ($relative -match '(^|/)(out|build|release|node_modules|\.git|\.vs)(/|$)') {throw "Unexpected generated folder ($relative)"}
            $sourceFiles.Add($relative)
        }
    }
    return $sourceFiles.ToArray()
}
