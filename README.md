# NxEmu

NxEmu is a free, open-source Nintendo Switch emulator for Windows, Linux and macOS, written in C++.

## Installation

The latest stable releases are available [here](https://www.nxemu.com/downloads.html).

## Building

```bash
git clone --recursive https://github.com/N3xoX1/nxemu.git
```

On Windows, install Visual Studio 2022 with Desktop development with C++ and the Vulkan SDK.
The encrypted-content loader also requires OpenSSL 3 headers and libcrypto. For the
checked-in Visual Studio projects, place them under `external\openssl\include` and
`external\openssl\lib`, or set the MSBuild property `NxEmuOpenSSLDir`.
Open the repository's `nxemu.sln` to use the maintained Visual Studio projects, or run
`src\script\build.cmd Release`. These projects remain checked in and are maintained alongside CMake.

Alternatively, build the RmlUi frontend with CMake:

```powershell
./src/script/build_windows.ps1 Release
```

On Linux, use `sh src/script/build_linux.sh Release`.
On macOS with Xcode installed, use `sh src/script/build_macos.sh Release`.
For Android, use `sh src/script/build_android.sh Release` with JDK 17, Android SDK 36 and NDK 30.0.16248370.
Each script accepts a build directory after the configuration; the desktop scripts also accept extra CMake options.

### Profile guided optimization (Windows)

The released Windows builds optimize the CPU, video and OS modules with MSVC profile guided optimization (PGO).
To build the same way, with the published profiles (downloaded on first use):

```powershell
./src/script/build_windows.ps1 Release build/windows-x64-ninja -DNXEMU_PGO=USE
```

To train new profiles, build the instrumented modules, play each game long enough to reach real gameplay, then build with the result:

```powershell
./src/script/build_windows.ps1 Release build/windows-x64-ninja -DNXEMU_PGO=GENERATE
./src/script/pgo_train.ps1 -Game <game file> -Seconds 900
./src/script/build_windows.ps1 Release build/windows-x64-ninja -DNXEMU_PGO=USE -DNXEMU_PGO_DIR=build/windows-x64-ninja/pgo
```

Linking GENERATE again resets the profiles, so keep a copy of trained ones.
To publish them, pack the `.pgd` files with `cmake -E tar cJf windows-x64.tar.xz nxemu-cpu.pgd nxemu-video.pgd nxemu-os.pgd`,
attach the archive to a new release of [nxemu_pgo](https://github.com/N3xoX1/nxemu_pgo), and update the URL and SHA256 in `src/cmake/modules/nxemu_pgo.cmake`.

To generate a separate Visual Studio 2022 solution manually, run:

```powershell
cmake --preset windows-x64
```

Open `build/windows-x64/nxemu.sln`, or build it with `cmake --build --preset windows-x64-release`.
Run the configure command again to regenerate this solution after changing CMake files.
The generated projects stay in the build directory; they do not replace the checked-in solution.
Changes to sources, dependencies or build options must be reflected in both maintained build systems.

GitHub Actions builds Windows x64, Linux x64, macOS arm64 and Android arm64 on pull requests and pushes to master.
Desktop jobs run the frontend-settings compatibility test; Android runs its Gradle unit tests and checks native libraries in the APK.
The jobs publish desktop archives or an APK and cache compiler outputs (sccache on Windows, ccache elsewhere).
The macOS job also caches the pinned MoltenVK runtime; Linux, macOS and Android retain supported ThinLTO caches.
The Linux job packages the same Release build as both a tarball and an AppImage, then checks
the AppImage's resources, modules and shared-library dependencies without recompiling.

To build an AppImage locally, run `bash src/script/build-appimage.sh`.
To package an existing Release build, run `bash src/script/build-appimage.sh --skip-build`.
The output is `build/appimage/NxEmu-<arch>.AppImage`.

To run the desktop settings test locally, configure with `-DNXEMU_BUILD_UI_SETTINGS_TESTS=ON`,
build `nxemu_ui_settings_tests`, then run `ctest --test-dir <build-directory> -C Release --output-on-failure`.

Encrypted `.xci` and `.nsp` dumps are supported. Keys are read from the user
directory's `keys/prod.keys` (and `title.keys` if present), or from the directory
pointed to by `NXEMU_KEYS_DIR`. On a portable Release build this is typically
`bin\x64\Release\user\keys`.

## Testing Encrypted Content

Build **Release|x64** first; the loader tests link against its object files.

```powershell
tests\run-loader-tests.ps1 -Rom "path\to\game.xci"
# Upstream's synthetic sparse/decrypted-container and update-selection tests:
tests\run-loader-tests.ps1 -Sparse
tests\run-loader-tests.ps1 -Runtime -Rom "path\to\game.xci"
# Observe longer runs and verify that frames continue to be submitted:
tests\run-loader-tests.ps1 -Runtime -Seconds 180 -Rom "path\to\game.xci"
```

The runtime smoke test uses an isolated user directory and forcibly terminates
after the observation window; it does not test shutdown or game playability.

The graphics-device selector, interface and game renderer share the same device
order. Existing configurations are migrated once to retain the card selected
in the old interface. The chosen GPU is used even when another card drives the
monitor; an unavailable GPU or unsupported presentation path produces an error
instead of silently selecting a different card.

`tests\run-loader-tests.ps1 -GpuSelection` tests ordering and migration. Runtime
tests also compare the interface and game GPU names and check saved selection.
For multi-GPU testing, set `NXEMU_SMOKE_GPU_INDEX`, optionally
`NXEMU_SMOKE_GPU_ORDER=1` for the new ordering, and `NXEMU_SMOKE_DISPLAY` to an
attached display name or adapter-name substring. These affect the isolated test
configuration only.

## Libretro core

Windows x64 builds include `nxemu_libretro.dll`. Build/install instructions,
core options, data paths and current limitations are documented in
[src/nxemu-libretro/README.md](src/nxemu-libretro/README.md).

## Contributing

Contributions are welcome via pull requests.

## Links

- [Website](https://www.nxemu.com)
- [About](https://www.nxemu.com/about.html)
- [Discord](https://discord.gg/hEa4hNyFWU)

## License

NxEmu is licensed under the [GNU General Public License v3.0](./license.txt).
