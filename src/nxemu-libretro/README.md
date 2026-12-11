# NxEmu libretro (Windows x64)

This is an in-process core: RetroArch loads the real NxEmu loader, CPU, OS,
video and input modules. It does not launch `nxemu.exe`. It accepts the same
XCI/NSP, decrypted containers and homebrew formats as the standalone emulator.

## Build and install

Use the existing Visual Studio 2022 C++ build prerequisites, Python 3 and Vulkan SDK:

```powershell
src\nxemu-libretro\build.ps1 -InstallTo "I:\juegos\RetroArch-Win64"
# After building Release|x64 through nxemu.sln:
src\nxemu-libretro\build.ps1 -SkipEmulatorBuild
```

The solution includes `nxemu_libretro`. CMake exposes the optional target with
`-DNXEMU_BUILD_LIBRETRO=ON` on Windows. The PowerShell Release package is produced
in `build/libretro/Release`.

A distributed build is just two files:

```
cores/nxemu_libretro.dll
info/nxemu_libretro.info
```

`nxemu_libretro.dll` embeds the five emulator modules (cpu, input, loader,
operating_system, video), `SDL3.dll`, `libcrypto-4-x64.dll` and
`game_defaults.json`. On first load it unpacks them to
`<system>/nxemu/modules/<bundle id>/` (the libretro location for core data) and
reuses that directory afterwards; the bundle id is a hash of the contents, so a new
build unpacks again and removes the old directory. The modules are not linked
statically into one image: `nxemu-loader` and `nxemu-os` carry different
definitions of the same kernel/memory types, so merging them would silently
corrupt memory. Keeping them as separate DLLs preserves that isolation.

Builds from the Visual Studio or CMake targets do not embed the modules; they leave
a loose `nxemu-modules` tree beside the core, which the core uses when it finds no
embedded bundle. Use `build.ps1` to produce the single-file core.

The build packages no keys, firmware or games. Put your console keys in
`<RetroArch system directory>/nxemu/keys/prod.keys` and, if needed, `title.keys`.
The existing `NXEMU_KEYS_DIR` environment variable takes precedence.

Load **Nintendo - Switch (NxEmu)** and then load the game's full file path.

## Options and data

The menu exposes 129 persisted settings from the emulator plus frontend output
resolution, connected controller count and analog deadzone. Categories include
CPU, graphics, GPU accuracy/custom behaviors, audio, console language/region,
docked mode, memory, applets and eight controller ports including vibration.
`generate_options.py` derives the catalog from NxEmu's setting identifiers,
tables and enum serializers. Regenerate it when those tables change.

The default **Configuration file / emulator default** retains native configuration
and automatic per-title defaults. An explicit core option overrides native global
and title settings for that session; RetroArch can save its own per-game options.
CPU, GPU, system and controller changes require reloading content. Volume and
mute also update while content is running. Free-form paths, arbitrary RNG/RTC
values and add-on/cheat lists remain editable in `system/nxemu/NxEmu.config`.
Window, monitor, audio-device and host button mappings belong to RetroArch.

The selected Vulkan device uses NxEmu's shared ordering (NVIDIA, AMD, Intel,
other devices), independent of the GPU driving the monitor. Device 0 selects
the first device in that order; there is no silent fallback for an invalid index.

Data paths use the directories reported by the frontend:

| Data | Location |
|---|---|
| Native configuration | `<system>/nxemu/NxEmu.config` |
| Keys | `<system>/nxemu/keys/` |
| Unpacked emulator modules | `<system>/nxemu/modules/` |
| NAND, in-game saves, SD, shaders and logs | `<save>/nxemu/` |

RetroArch may append the core/content name to its save directory depending on
its sorting options. In-game saves use the emulated NAND; they are not an SRAM
block exposed through `retro_get_memory_data`.

## Frontend behavior and limits

Vulkan performs GPU emulation and post-processing. The final frame is downloaded
and supplied as XRGB8888, so RetroArch can display it with its own video driver.
This implementation does not negotiate a shared libretro Vulkan device or
zero-copy hardware frames; readback/copy has a performance cost. Windows and
a Vulkan-capable GPU are required even when RetroArch uses another video driver.

Stereo 48 kHz PCM is mixed in the emulator and delivered from `retro_run`.
RetroPad buttons/sticks support eight ports, with frontend deadzone, controller
type selection, frontend rumble, single-pointer touch and common keyboard keys.
Gyro, camera, microphone capture and frontend Amiibo selection are not bridged.

Packages that contain several programs (for example Deathsmiles I-II, whose
launcher starts each game as a separate program of the same NSP) are supported
as in the standalone emulator. When the guest asks the console to run another
program, the core queues the request, tears the session down on the frontend
thread and relaunches that program index, carrying over the user channel. When a
secondary program exits it returns to the program that started it; when the main
program exits the core asks RetroArch to close the content. Reset always boots
program 0 again.

The core pauses guest execution when the frontend stops calling `retro_run`
and resumes when calls return. Unload drains guest threads and disables module
callbacks before unloading DLLs. Reset performs a clean unload and reload.
Save states, rewind, run-ahead and libretro cheat APIs are unavailable because
NxEmu has no corresponding state API; ordinary in-game saves are supported.

## Verification

```powershell
tests\run-libretro-tests.ps1 -Rom "path\game.xci" -Seconds 20 -Reload
tests\run-libretro-tests.ps1 -Rom "path\game.xci" -Seconds 25 -Reset
```

To test through an installed RetroArch (network RetroPad on port 55400 and
commands on 55355, enabled only for that session through an appended config):

```powershell
tests\run-retroarch-test.ps1 -Rom "path\game.nsp" -InputAt 20,30,40 -CaptureAt 35,50,65 -CloseAt 80
```

Screenshots go to RetroArch's `screenshots` directory and the log to
`build\retroarch-test\retroarch.log`. Inspect the images; file size alone does not
prove a correct frame. The ABI harness also dumps `frame-<tick>.ppm` every five
seconds into the test save directory.

The ABI harness checks nonblack video, nonzero PCM, frontend-thread callbacks,
pause/resume and clean unloading/reloading. It sends test controller input and
writes a PPM frame into the isolated test save directory. It exits with failure
when these checks fail. A timeout stops only the dedicated test process.

RetroArch 1.21.0 was also tested with its Vulkan/XAudio2 drivers: Cuphead for
1,800 frontend frames and Pokémon Escarlata for 2,400 frontend frames, with
screenshots and normal core/process teardown. These confirm startup and
presentation, not complete-game compatibility.
