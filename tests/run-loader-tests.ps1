param([string]$Rom, [switch]$Runtime, [switch]$Sparse, [switch]$GpuSelection, [ValidateRange(10,600)][int]$Seconds = 20)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $environmentLines = & $env:ComSpec /d /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=x64 -host_arch=x64 >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'Could not initialize the MSVC environment.' }
    foreach ($line in $environmentLines) {
        if ($line -match '^([^=]+)=(.*)$' -and $Matches[1] -notin @('HOME','CODEX_HOME')) {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}
$out = Join-Path $repo 'bin\x64\Release'
if ($GpuSelection) {
    & cl.exe /nologo /utf-8 /std:c++20 /EHsc /MT /O2 /DWIN32 "/I$repo\src" "/I$repo\external\vulkan-headers\include" "$PSScriptRoot\unit\gpu_selection.cpp" "/Fo$out\gpu_selection_tests.obj" "/Fe$out\gpu_selection_tests.exe"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & "$out\gpu_selection_tests.exe"
    exit $LASTEXITCODE
}
if ($Runtime) {
    if (!$Rom) { throw '-Runtime requires -Rom.' }
    $libs = @('nxemu-core','common','yuzu_common','fmt') | ForEach-Object { Join-Path $out "lib\$_.lib" }
    $includes = @('src','src\3rd_party','external\fmt\include','external\boost','external\vulkan-headers\include') | ForEach-Object { '/I' + (Join-Path $repo $_) }
    $presenter = Join-Path $repo 'build\x64\Release\nxemu\ui_presenter.obj'
    & cl.exe /nologo /utf-8 /std:c++20 /EHsc /MT /O2 /DNOMINMAX /DWIN32 /D_WIN32 /DBOOST_ALL_NO_LIB @includes (Join-Path $PSScriptRoot 'runtime_smoke.cpp') "/Fo$out\runtime_smoke.obj" "/Fe$out\runtime_smoke.exe" /link /OPT:REF /INCREMENTAL:NO $presenter @libs shell32.lib ole32.lib user32.lib advapi32.lib ws2_32.lib shlwapi.lib
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (!$env:NXEMU_KEYS_DIR) { $env:NXEMU_KEYS_DIR = Join-Path $out 'user\keys' }
    $scratch = Join-Path $repo ('build\runtime-smoke-' + [guid]::NewGuid().ToString('N'))
    # Windows chooses portable data relative to the process executable, not AppInit's directory.
    $scratchUser = Join-Path $scratch 'user'
    New-Item -ItemType Directory -Path $scratchUser -Force | Out-Null
    Copy-Item -LiteralPath "$out\runtime_smoke.exe" -Destination $scratch
    Get-ChildItem -LiteralPath $out -Filter '*.dll' | Copy-Item -Destination $scratch
    Write-Host "Isolated runtime data and log: $scratchUser"
    & "$scratch\runtime_smoke.exe" $repo $scratchUser $Rom $Seconds
    $runtimeExit = $LASTEXITCODE
    $log = Join-Path $scratchUser 'log\nxemu_log.txt'
    if (Test-Path -LiteralPath $log) {
        $critical = Select-String -LiteralPath $log -SimpleMatch '<Critical>' | Select-Object -First 1
        if ($critical) {
            Write-Host "FAIL: critical runtime log entry: $($critical.Line)"
            if ($runtimeExit -eq 0) { $runtimeExit = 8 }
        }
        $uiMatch = Select-String -LiteralPath $log -Pattern 'UI Vulkan GPU \d+: (.+)$' | Select-Object -First 1
        $gameMatch = Select-String -LiteralPath $log -Pattern 'Report:\d+: Device: (.+)$' | Select-Object -First 1
        if ($uiMatch -and $gameMatch) {
            $uiGpu = $uiMatch.Matches[0].Groups[1].Value.Trim()
            $gameGpu = $gameMatch.Matches[0].Groups[1].Value.Trim()
            Write-Host "FrontendGpu=$uiGpu GameGpu=$gameGpu"
            if ($uiGpu -ne $gameGpu -and $runtimeExit -eq 0) { $runtimeExit = 9 }
        } elseif ($runtimeExit -eq 0) {
            Write-Host 'FAIL: GPU selection could not be verified in both renderers.'
            $runtimeExit = 9
        }
    }
    exit $runtimeExit
}
$objects = @(Get-ChildItem (Join-Path $repo 'build\x64\Release\nxemu-loader') -Filter '*.obj' | ForEach-Object FullName)
if (!$objects.Count) { throw 'Build Release x64 nxemu.sln first.' }
$libs = @('common','yuzu_common','fmt','lz4','zlib','zstd') | ForEach-Object { Join-Path $out "lib\$_.lib" }
$includes = @('src','src\nxemu-loader','src\3rd_party','external\fmt\include','external\boost','external\openssl\include') | ForEach-Object { '/I' + (Join-Path $repo $_) }
$testName = if ($Sparse) { 'sparse_loader_tests' } else { 'loader_crypto_tests' }
$source = if ($Sparse) { 'unit\sparse_loader\sparse_loader.cpp' } else { 'loader_crypto_tests.cpp' }
& cl.exe /nologo /utf-8 /std:c++20 /EHsc /MT /O2 /DNOMINMAX /DWIN32 /D_WIN32 /D_CRT_SECURE_NO_WARNINGS /DBOOST_ALL_NO_LIB @includes (Join-Path $PSScriptRoot $source) "/Fo$out\$testName.obj" "/Fe$out\$testName.exe" /link /OPT:REF /INCREMENTAL:NO @objects @libs (Join-Path $repo 'external\openssl\lib\libcrypto.lib') shell32.lib ole32.lib user32.lib advapi32.lib ws2_32.lib shlwapi.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
if ($Sparse) { & "$out\$testName.exe" }
elseif ($Rom) { & "$out\$testName.exe" $Rom } else { & "$out\$testName.exe" }
exit $LASTEXITCODE
