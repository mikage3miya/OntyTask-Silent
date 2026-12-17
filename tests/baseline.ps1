param([ValidateRange(1,1000)][int]$Runs = 30)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..").Path
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$init = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$work = New-Item -ItemType Directory "$repo\build\m0-$(Get-Date -Format yyyyMMdd-HHmmss)"
Write-Host $work.FullName
Copy-Item -Path "$repo\src","$repo\assets","$repo\translations","$repo\*.vcxproj","$repo\version" -Destination $work -Recurse
Push-Location $work
try {
    foreach ($local in 'false','true') {
        & "$vs\MSBuild\Current\Bin\MSBuild.exe" OntyTask.vcxproj /p:Configuration=Release /p:Platform=x64 /p:LocalDistribution=$local "/p:VisionRoot=$repo\build\vision410" /v:minimal
        if ($LASTEXITCODE) { throw 'MSBuild' }
    }
    Get-ChildItem bin -Filter *.exe -Recurse | ForEach-Object {
        $binary = $_.FullName
        "$($binary.Substring($work.FullName.Length)) $($_.Length) $((Get-FileHash $binary).Hash)"
        cmd.exe /d /c "call ""$init"" >nul && dumpbin /dependents ""$binary""" | Select-String '\.dll$'
        if ($LASTEXITCODE) { throw 'dumpbin' }
    } | Out-File manifest.txt -Encoding utf8
    cmd.exe /d /c "call ""$init"" && cl /std:c++20 /utf-8 /EHsc /MT /O2 ""$PSScriptRoot\baseline.cpp"" user32.lib"
    if ($LASTEXITCODE) { throw 'compile' }
    foreach ($variant in 'public','local') {
        $source = if ($variant -eq 'local') { 'bin\x64\local' } else { 'bin\x64' }
        $dir = New-Item -ItemType Directory $variant
        Copy-Item "$source\*.exe" $dir
        Push-Location $dir
        try {
            & ..\baseline.exe $Runs
            if ($LASTEXITCODE) { throw "Regression in $variant" }
        } finally { Pop-Location }
    }
} finally { Pop-Location }
