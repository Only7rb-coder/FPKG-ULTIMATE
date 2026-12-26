# PS4 build and package guide

> **Status:** this is an experimental homebrew port, not a hardware-validated release. A successful cross-build does not establish that a package will boot on every firmware. See [on-device usage and limitations](ON_DEVICE_USAGE.md) before installing it.

## Requirements

- A Linux x86-64 build host (the makefile also has an ARM64/QEMU path, which is not currently validated).
- OpenOrbis PS4 Toolchain, using an installation compatible with SDK v0.5.4-era headers and libraries. The makefile expects `link.x`, `crt1.o`, C++ headers, SDL2, FreeType, and `bin/linux/{create-fself,create-gp4,PkgTool.Core}` under the toolchain root.
- Clang/Clang++ and `ld.lld` on `PATH` (or pass `PS4_CC`, `PS4_CXX`, and `PS4_LD` to make).
- GNU Make and CMake 3.20+ for the optional CMake wrapper.

Set the toolchain location. The default is `/opt/OpenOrbis/PS4Toolchain`:

```bash
export OO_PS4_TOOLCHAIN="$HOME/PS4Toolchain"
```

## Build a fake-signed package

The direct build is the canonical path; CMake delegates to this same makefile so there is only one link/package recipe:

```bash
./scripts/build_ps4.sh Release
```

Equivalent direct invocation:

```bash
make -f Makefile.ps4 -j"$(nproc)" BUILD_TYPE=Release pkg
```

Debug build:

```bash
./scripts/build_ps4.sh Debug
```

CMake wrapper (use a separate build directory):

```bash
cmake -S . -B build/cmake-ps4 \
  -DPKGI_ENABLE_PS4_TOOLCHAIN=ON \
  -DPKGI_OPENORBIS_TOOLCHAIN_ROOT="$OO_PS4_TOOLCHAIN" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake-ps4 --target ps4_pkg --parallel
```

Expected outputs:

```text
build/ps4/Release/eboot.bin
build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg
```

Generated SFO data and staged assets live under `build/ps4/<configuration>/`; the build does not rewrite the tracked `sce_sys/param.sfo` or other source assets. `make -f Makefile.ps4 clean` removes only the selected configuration's build directory.

## Package contents and metadata

The build creates `param.sfo` with title ID `PKGI90001`, content ID `IV0000-PKGI90001_00-PKGIULTIMATE0000`, title `PKGi+ Ultimate`, and version `01.00`. It stages the generated `eboot.bin`, `icon0.png`, bundled fonts, the current `sce_sys/about/right.sprx`, and the repository's `sce_module` PRXs into a GP4 project before invoking `PkgTool`. The optional `pic1.png` launch splash is deliberately omitted so the console does not remain on the large-title splash while the app starts.

Do not replace SDK PRXs with files from an unrelated firmware/toolchain. Confirm the provenance and licensing of PRX files before redistributing a package.

## Verify before transfer

At minimum, confirm that the expected files exist and are non-empty:

```bash
test -s build/ps4/Release/eboot.bin
test -s build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg
od -An -tx1 -N16 build/ps4/Release/eboot.bin
od -An -tx1 -N16 build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg
```

If the toolchain's `PkgTool.Core` offers `pkg_listentries`, use it to inspect the final package and verify that `eboot.bin`, `sce_sys/param.sfo`, both SCE images, fonts, and required PRXs are present. The exact `PkgTool` subcommand may vary by toolchain distribution.

## Common build failures

- **`create-fself`/`create-gp4`/`PkgTool.Core` not found:** set `OO_PS4_TOOLCHAIN` to the root that contains `bin/linux/`.
- **Clang or linker missing:** install the LLVM version supported by the chosen OpenOrbis release or set `PS4_CC`, `PS4_CXX`, and `PS4_LD` explicitly.
- **Missing SDL2 or FreeType headers/libraries:** this code still uses SDL2 for the PS4 window, rendering, event loop, and controller events, and uses the toolchain FreeType interface. The required libraries must be present in the OpenOrbis toolchain; host development packages do not satisfy a console link.
- **PkgTool command syntax differs:** distributions have shipped different wrappers/versions. Check that installation's `PkgTool.Core` help and adjust its invocation; do not treat a generated GP4 or ELF as an installable PKG.
- **App installs but does not boot:** check the firmware, required module versions, title metadata, and GoldHEN setup. A fake-signed package is not a Sony retail-signed package.

## GitHub Actions artifact

The workflow has a dedicated **PS4 PKG (OpenOrbis v0.5.4)** job. It downloads the official v0.5.4 LLVM 18 toolchain release, runs the same `Makefile.ps4` package target, checks that `eboot.bin` and the PKG are non-empty, and uploads them as the `pkgi-ultimate-PS4-Release` artifact. On version tags, the release workflow also attaches the raw `.pkg` alongside the platform archives.

After a successful run, download the artifact from the run's **Artifacts** section. It contains the PKG and `eboot.bin` for inspection.

## Verification boundary

The GitHub Actions job is intended to verify cross-compilation and GP4/PKG generation with the official OpenOrbis v0.5.4 toolchain. It cannot verify that the app installs or runs correctly on a specific console. Installation, boot, network TLS, controller input, sleep/restart recovery, and GoldHEN behavior still require testing on a jailbroken PS4. No real-hardware verification is implied by a green CI run.
