param([switch]$SkipEmulatorBuild, [string]$InstallTo)
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$msbuild = Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
$env:GIT_CONFIG_COUNT = '0' # cmd.exe drops empty values in inherited per-process Git configuration.
& python "$PSScriptRoot\generate_options.py"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
if (!$SkipEmulatorBuild) {
    & $msbuild "$repo\nxemu.sln" /m:4 /nr:false /p:Configuration=Release /p:Platform=x64 /nologo /verbosity:quiet
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $lines = & $env:ComSpec /d /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=x64 -host_arch=x64 >nul && set"
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$' -and $Matches[1] -notin @('HOME','CODEX_HOME')) {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}
$out = Join-Path $repo 'bin\x64\Release'
$package = Join-Path $repo 'build\libretro\Release'
New-Item -ItemType Directory -Path $package -Force | Out-Null
# The five modules and their dependencies are embedded in the core DLL as resources and are
# unpacked into <system>/nxemu/modules at load time, so cores/ only needs nxemu_libretro.dll.
$stage = Join-Path $repo 'build\libretro\stage'
$bundleOut = Join-Path $repo 'build\libretro\bundle'
& "$PSScriptRoot\package.ps1" -Package $stage -ModulesOnly
& "$PSScriptRoot\make_bundle.ps1" -Modules "$stage\nxemu-modules" -Out $bundleOut
& rc.exe /nologo /fo "$bundleOut\bundle.res" "$bundleOut\bundle.rc"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$libs = @('nxemu-core','common','yuzu_common','fmt') | ForEach-Object { Join-Path $out "lib\$_.lib" }
$includes = @('src','src\3rd_party','external\fmt\include','external\boost') | ForEach-Object { '/I' + (Join-Path $repo $_) }
& cl.exe /nologo /utf-8 /std:c++20 /EHsc /MT /O2 /LD /Zi /DWIN32 /D_WIN32 /DNDEBUG /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DBOOST_ALL_NO_LIB @includes "$PSScriptRoot\core.cpp" "/Fd$package\compiler.pdb" "/Fo$package\nxemu_libretro.obj" "/Fe$package\nxemu_libretro.dll" /link /OPT:REF /INCREMENTAL:NO "$bundleOut\bundle.res" @libs user32.lib shell32.lib ole32.lib advapi32.lib ws2_32.lib shlwapi.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Remove-Item -LiteralPath "$package\nxemu-modules" -Recurse -Force -ErrorAction SilentlyContinue
& "$PSScriptRoot\package.ps1" -Package $package -Embedded -InstallTo $InstallTo
Write-Host "Core (modules embedded): $package\nxemu_libretro.dll"
