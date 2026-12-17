param([Parameter(Mandatory)][string]$Build,[string]$LegacyExe)
$ErrorActionPreference = 'Stop'
$work = (Resolve-Path $Build).Path
if ($LegacyExe) { $LegacyExe = (Resolve-Path $LegacyExe).Path }
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$init = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$dir = New-Item -ItemType Directory "$work\m2-$(Get-Date -Format yyyyMMdd-HHmmss)"
Write-Host $dir.FullName
Copy-Item "$work\public\*.onty" $dir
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

function Assert-ExitCode([string]$App,[string]$Mode,[string]$File,[int]$Expected) {
    $process = [Diagnostics.ProcessStartInfo]::new($App, "$Mode ""$dir\$File""")
    $process.UseShellExecute = $false
    $process.WorkingDirectory = $work
    $process.WindowStyle = 'Hidden'
    $child = [Diagnostics.Process]::Start($process)
    try {
        if (!$child.WaitForExit(15000)) { throw "Timeout $Mode $File" }
        if ($child.ExitCode -ne $Expected) { throw "$Mode $File expected $Expected got $($child.ExitCode)" }
    } finally { $child.Dispose() }
}

Push-Location $dir
try {
    $libs='gdiplus.lib comdlg32.lib comctl32.lib uxtheme.lib shell32.lib user32.lib gdi32.lib winmm.lib oleacc.lib ole32.lib oleaut32.lib advapi32.lib uuid.lib'
    $cv = "$PSScriptRoot\..\build\vision410\native"
    cmd.exe /d /c "call ""$init"" && cl /nologo /EHsc /std:c++20 /utf-8 /O2 /MT /DNDEBUG /I..\src ""$PSScriptRoot\resources.cpp"" ..\build\x64\*.obj $libs ""$cv\lib\opencv_imgproc4100.lib"" ""$cv\lib\opencv_core4100.lib"" ""$cv\3rdparty\lib\zlib.lib"" /link /LTCG /subsystem:console /out:resource-test.exe"
    if ($LASTEXITCODE) { throw 'link failed' }
    & .\resource-test.exe
    if ($LASTEXITCODE) { throw 'resource regression' }
    foreach ($variant in 'public','local') {
        $bin = New-Item -ItemType Directory "$dir\$variant"
        Copy-Item "$work\$variant\*.exe" $bin
        Copy-Item "$dir\Templates" $bin -Recurse
        $app = "$bin\OntyTask.exe"
        Assert-ExitCode $app --validate-only '宏 A.onty' 0
        Assert-ExitCode $app --validate-only '宏 B.onty' 0
        Assert-ExitCode $app --validate-only invalid.onty 3
        Assert-ExitCode $app --validate-only missing.onty 9
        Assert-ExitCode $app --play '宏 A.onty' 5
        Assert-ExitCode "$bin\OntyLaunch.exe" '' '宏 B.onty' 5
        $index = Get-Content "$bin\Templates\index.json" -Encoding UTF8 -Raw | ConvertFrom-Json
        $png = "$bin\Templates\$($index.templates[0].sha256).png"
        Rename-Item -LiteralPath $png -NewName 'saved.png'
        Assert-ExitCode $app --play '宏 A.onty' 9
        [IO.File]::WriteAllText($png,'corrupt')
        Assert-ExitCode $app --play '宏 A.onty' 10
        [IO.File]::Copy("$bin\Templates\saved.png",$png,$true)
        Assert-ExitCode $app --validate-only '宏 A.onty' 0
        Write-Host "$variant CLI passed"
    }
    if ($LegacyExe) {
        Assert-ExitCode $LegacyExe --validate-only '宏 A.onty' 3
        Write-Host 'Legacy v5 rejection passed'
    }
} finally { Pop-Location }
