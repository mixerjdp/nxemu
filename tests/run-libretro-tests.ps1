param([Parameter(Mandatory)][string]$Rom, [int]$Seconds=20, [switch]$Reload, [switch]$Reset, [switch]$SkipEmulatorBuild)
$ErrorActionPreference='Stop'
$repo=Split-Path $PSScriptRoot -Parent
& "$repo\src\nxemu-libretro\build.ps1" -SkipEmulatorBuild:$SkipEmulatorBuild
if ($LASTEXITCODE -ne 0) { throw 'Core build failed.' }
$out="$repo\build\libretro"
& cl.exe /nologo /std:c++20 /EHsc /MT /O2 /DNOMINMAX "/I$repo\src" "$PSScriptRoot\libretro_smoke.cpp" "/Fo$out\libretro_smoke.obj" "/Fe$out\libretro_smoke.exe"
if ($LASTEXITCODE -ne 0) { throw 'Harness build failed.' }
$system="$repo\build\libretro-test-system"
$saves="$out\test-data"
New-Item -ItemType Directory -Path "$system\nxemu\keys",$saves -Force | Out-Null
# Reuse the caller's authorized local keys without writing them into source control.
if (!$env:NXEMU_KEYS_DIR) { $env:NXEMU_KEYS_DIR="$repo\bin\x64\Release\user\keys" }
$arguments=@('"'+"$out\Release\nxemu_libretro.dll"+'"','"'+$Rom+'"','"'+$system+'"','"'+$saves+'"',"$Seconds")
if ($Reset) { $arguments+='reset' } elseif ($Reload) { $arguments+='reload' }
$log="$out\smoke.log"
$process=Start-Process -FilePath "$out\libretro_smoke.exe" -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput $log -RedirectStandardError "$out\smoke-error.log"
$limit=[Math]::Max(60,$Seconds*$(if($Reload){2}else{1})+45)
if (!$process.WaitForExit($limit*1000)) {
    # Only the dedicated test process is stopped on a timeout, never a user frontend.
    Stop-Process -Id $process.Id
    throw "Libretro test timed out. Inspect $log"
}
Get-Content -LiteralPath $log -Tail 18
if ($process.ExitCode -ne 0) { throw "Libretro test failed ($($process.ExitCode))." }
