param([Parameter(Mandatory)][string]$Zip)
$ErrorActionPreference = 'Stop'
if ((Get-FileHash $Zip).Hash -ne '3810BCA2B1D1C572912DF0AC3888126341F3762DFD28E91068C805FB656D0E51') { throw 'Unexpected OpenCV archive' }
$zipPath = (Resolve-Path $Zip).Path
$root = New-Item -ItemType Directory "$PSScriptRoot\..\build\vision410"
Push-Location $root
try {
    tar.exe -xf $zipPath
    if ($LASTEXITCODE) { throw 'extract' }
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
    $init = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    $flags = '-G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_LIST=core,imgproc -DBUILD_SHARED_LIBS=OFF -DBUILD_WITH_STATIC_CRT=ON -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DWITH_IPP=OFF -DWITH_OPENCL=OFF -DWITH_ITT=OFF -DWITH_OPENEXR=OFF -DWITH_FFMPEG=OFF -DWITH_ADE=OFF -DWITH_PROTOBUF=OFF -DBUILD_JAVA=OFF -DOPENCV_SKIP_PYTHON_LOADER=ON -DCPU_DISPATCH=AVX2 -DBUILD_ZLIB=ON'
    cmd.exe /d /c "call ""$init"" && cmake -S opencv-4.10.0 -B native $flags && cmake --build native --target opencv_imgproc --parallel 6"
    if ($LASTEXITCODE) { throw 'OpenCV build failed' }
} finally { Pop-Location }
