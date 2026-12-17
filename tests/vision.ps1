$ErrorActionPreference = 'Stop'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$init = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$root = New-Item -ItemType Directory "$PSScriptRoot\..\build\m1-$(Get-Date -Format yyyyMMdd-HHmmss)"
Write-Host $root.FullName
Push-Location $root
try {
    $cv = '..\vision410\opencv-4.10.0\modules'
    $out = '..\vision410\native'
    cmd.exe /d /c "call ""$init"" && cl /nologo /EHsc /std:c++20 /utf-8 /O2 /MT /DNDEBUG /I$out /I$cv\core\include /I$cv\imgproc\include ""$PSScriptRoot\vision.cpp"" $out\lib\opencv_imgproc4100.lib $out\lib\opencv_core4100.lib $out\3rdparty\lib\zlib.lib user32.lib gdi32.lib gdiplus.lib && dumpbin /dependents vision.exe"
    if ($LASTEXITCODE) { throw 'compile' }
    Get-FileHash vision.exe | Format-List
    & .\vision.exe | Tee-Object metrics.txt
    if ($LASTEXITCODE) { throw 'vision regression' }
} finally { Pop-Location }
