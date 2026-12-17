$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path "$PSScriptRoot\..").Path
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$init = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$work = New-Item -ItemType Directory "$repo\build\m4-$(Get-Date -Format yyyyMMdd-HHmmss)"
Write-Host $work.FullName
Copy-Item -Path "$repo\src","$repo\assets","$repo\translations","$repo\*.vcxproj","$repo\version" -Destination $work -Recurse
Push-Location $work
try {
    foreach ($local in 'false','true') {
        & "$vs\MSBuild\Current\Bin\MSBuild.exe" OntyTask.vcxproj /p:Configuration=Release /p:Platform=x64 /p:LocalDistribution=$local "/p:VisionRoot=$repo\build\vision410" /v:minimal
        if ($LASTEXITCODE) { throw 'MSBuild' }
    }
    # Console-only. Never start either GUI executable or a playback process.
    $dir = New-Item -ItemType Directory "$work\model"
} finally { Pop-Location }
Add-Type -AssemblyName System.Drawing
foreach ($name in 'first','second','flat') {
    $bitmap = [Drawing.Bitmap]::new(32,16)
    try {
        for ($y=0;$y -lt 16;$y++) {
            for ($x=0;$x -lt 32;$x++) {
                $color = if (($name -eq 'first' -and $x -lt 12) -or ($name -eq 'second' -and $y -lt 8)) {
                    [Drawing.Color]::DarkBlue
                } else { [Drawing.Color]::White }
                $bitmap.SetPixel($x,$y,$color)
            }
        }
        $bitmap.Save("$dir\$name.png",[Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
}

Push-Location $dir
try {
    $libs='gdiplus.lib comdlg32.lib comctl32.lib uxtheme.lib shell32.lib user32.lib gdi32.lib winmm.lib oleacc.lib ole32.lib oleaut32.lib advapi32.lib uuid.lib'
    $cv = "$PSScriptRoot\..\build\vision410\native"
    cmd.exe /d /c "call ""$init"" && cl /nologo /EHsc /std:c++20 /utf-8 /O2 /MT /DNDEBUG /I..\src ""$PSScriptRoot\workspace.cpp"" ..\build\x64\*.obj $libs ""$cv\lib\opencv_imgproc4100.lib"" ""$cv\lib\opencv_core4100.lib"" ""$cv\3rdparty\lib\zlib.lib"" /link /LTCG /subsystem:console /out:workspace-test.exe"
    if ($LASTEXITCODE) { throw 'link failed' }
    & .\workspace-test.exe
    if ($LASTEXITCODE) { throw 'editor regression' }
} finally { Pop-Location }
