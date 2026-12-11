param([Parameter(Mandatory)][string]$Package, [string]$Configuration = 'Release', [string]$InstallTo,
      [switch]$ModulesOnly, [switch]$Embedded)
# Default: loose nxemu-modules tree beside the core (used by the Visual Studio and CMake targets).
# -ModulesOnly: stage just that tree so build.ps1 can embed it into the core DLL.
# -Embedded: the DLL already carries the modules; package only the DLL and its info file.
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
New-Item -ItemType Directory -Path $Package -Force | Out-Null
if (!$ModulesOnly) { Copy-Item -LiteralPath "$PSScriptRoot\nxemu_libretro.info" -Destination $Package }
$bundle = Join-Path $Package 'nxemu-modules'
if ($ModulesOnly) { Remove-Item -LiteralPath $bundle -Recurse -Force -ErrorAction SilentlyContinue }
if (!$Embedded) {
    New-Item -ItemType Directory -Path $bundle -Force | Out-Null
    Copy-Item -LiteralPath "$repo\config\game_defaults.json" -Destination $bundle
    foreach ($kind in @('loader','cpu','video','operating_system','input')) {
        New-Item -ItemType Directory -Path (Join-Path $bundle $kind) -Force | Out-Null
        $suffix = if ($Configuration -eq 'Debug') { '_d' } else { '' }
        $filename = switch ($kind) { 'operating_system' { "nxemu-os$suffix.dll" } default { "nxemu-$kind$suffix.dll" } }
        Copy-Item -LiteralPath "$repo\modules\x64\$kind\$filename" -Destination (Join-Path $bundle $kind)
    }
    New-Item -ItemType Directory -Path "$bundle\deps" -Force | Out-Null
    foreach ($filename in @('libcrypto-4-x64.dll','SDL3.dll')) {
        Copy-Item -LiteralPath "$repo\bin\x64\$Configuration\$filename" -Destination "$bundle\deps"
    }
}
if ($ModulesOnly) { return }
if ($InstallTo) {
    $retroarch = (Resolve-Path -LiteralPath $InstallTo).Path
    if (!(Test-Path -LiteralPath "$retroarch\retroarch.exe")) { throw 'InstallTo must be a RetroArch directory.' }
    New-Item -ItemType Directory -Path "$retroarch\cores","$retroarch\info" -Force | Out-Null
    Copy-Item -LiteralPath "$Package\nxemu_libretro.dll" -Destination "$retroarch\cores"
    Copy-Item -LiteralPath "$Package\nxemu_libretro.info" -Destination "$retroarch\info"
    if ($Embedded) {
        # The unpacked modules live under the system directory now; drop the old loose tree.
        Remove-Item -LiteralPath "$retroarch\cores\nxemu-modules" -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Copy-Item -LiteralPath $bundle -Destination "$retroarch\cores" -Recurse -Force
    }
}
