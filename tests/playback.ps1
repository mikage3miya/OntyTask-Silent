param([Parameter(Mandatory)][string]$Build,
      [ValidateSet('public','local')][string]$Variant='public',
      [switch]$Live)
$ErrorActionPreference='Stop'
$work=(Resolve-Path $Build).Path
$dir=New-Item -ItemType Directory "$work\m3-$Variant-$(Get-Date -Format yyyyMMdd-HHmmss)"
Write-Host $dir.FullName
Copy-Item "$work\$Variant\*.exe" $dir
$vs=& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$init=Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
Push-Location $dir
try {
    cmd.exe /d /c "call ""$init"" && cl /nologo /EHsc /std:c++20 /utf-8 /O2 /MT /DNDEBUG /DUNICODE /I..\src ""$PSScriptRoot\playback.cpp"" ..\src\engine\image_steps.cpp gdiplus.lib user32.lib gdi32.lib ole32.lib uuid.lib /Fe:OntyM3Fixture.exe"
    if ($LASTEXITCODE) { throw 'build failed' }
    if ($Live) {
        Write-Host 'Running real clicks in the synthetic fixture. Keep the desktop idle.'
        & .\OntyM3Fixture.exe
        if ($LASTEXITCODE) { throw 'M3 regression' }
    }
} finally { Pop-Location }
