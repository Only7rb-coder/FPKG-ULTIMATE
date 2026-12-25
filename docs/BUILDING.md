# Building PKGi+ Ultimate

## 1. PlayStation 4 Cross-Compilation (OpenOrbis PS4 Toolchain v0.5.4)

### Prerequisites

- **OpenOrbis PS4 Toolchain v0.5.4** installed at `/opt/OpenOrbis/PS4Toolchain` (or set `OO_PS4_TOOLCHAIN`).
- **LLVM / Clang 18** (`clang-18`, `clang++-18`, `ld.lld-18`).
- **x86_64 Linux**: uses `$(OO_PS4_TOOLCHAIN)/bin/linux/{create-fself,create-gp4,PkgTool.Core}` natively.
- **ARM64 (aarch64) Linux**: `Makefile.ps4` auto-detects `aarch64`, runs `create-fself` and `create-gp4` via `qemu-x86_64-static`, and invokes a native `linux-arm64` `PkgTool.Core` built from `maxton/LibOrbisPkg` at `$(OO_PS4_TOOLCHAIN)/bin/linux-arm64/PkgTool/PkgTool.Core`.

### Build Release & Debug `.pkg`

```bash
export OO_PS4_TOOLCHAIN=/opt/OpenOrbis/PS4Toolchain

# Release PS4 package (-O2 -DNDEBUG)
./scripts/build_ps4.sh Release
# Outputs:
#   build/ps4/Release/eboot.bin
#   build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg

# Debug PS4 package (-O0 -g -DPKGI_DEBUG=1)
./scripts/build_ps4.sh Debug
# Outputs:
#   build/ps4/Debug/eboot.bin
#   build/ps4/Debug/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg
```

### Verify Generated PS4 Package

```bash
# Inspect PKG table & inner entries
$OO_PS4_TOOLCHAIN/bin/linux-arm64/PkgTool/PkgTool.Core pkg_listentries \
    build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg

# Verify FSELF (4f 15 3d 1d) and PKG (7f 43 4e 54) magic bytes
od -An -tx1 -N16 build/ps4/Release/eboot.bin
od -An -tx1 -N16 build/ps4/Release/IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg
```

### PS4 Package Metadata (`Makefile.ps4`)

- **Title**: `PKGi+ Ultimate`
- **Title ID**: `PKGI90001`
- **Content ID**: `IV0000-PKGI90001_00-PKGIULTIMATE0000`
- **Version**: `01.00`
- **Bundled Modules**: `sce_module/libc.prx`, `sce_module/libSceFios2.prx`, `sce_sys/about/right.sprx`
- **Bundled Assets**: `assets/fonts/{ui_regular,ui_bold,ui_mono}.ttf`, `assets/images/icon0.png`, `sce_sys/icon0.png`, `sce_sys/pic1.png`

---

## 2. Native Linux Host Build (Development, Testing & Headless Verification)

### Prerequisites (Ubuntu 24.04)

```bash
sudo apt-get install -y cmake ninja-build pkg-config libsdl2-dev libfreetype-dev libcurl4-openssl-dev
```

### Build & Run Automated Tests

```bash
# Release build + CTest
./scripts/build_host.sh Release

# Debug build + CTest
./scripts/build_host.sh Debug
```

### Running the Host Simulator

```bash
# Interactive desktop launch
./build/host/Release/pkgi_ultimate --asset-dir ./assets

# Headless live sync + 1920x1080 screenshot capture
SDL_VIDEODRIVER=dummy ./build/host/Release/pkgi_ultimate \
    --data-dir /tmp/pkgi_demo \
    --asset-dir ./assets \
    --sync-live \
    --capture-screenshots ./screenshots
```
