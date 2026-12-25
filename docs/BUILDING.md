# Building PKGi+ Ultimate

## 1. PlayStation 4 Cross-Compilation (Experimental)

The GitHub Actions workflow now has a dedicated OpenOrbis v0.5.4 job that builds and uploads the PS4 `.pkg` on each push/PR. The package generation is CI-verified when that job passes; installation and runtime on real hardware remain unverified. See [PS4_BUILD.md](PS4_BUILD.md) for the artifact and local build instructions.

```bash
export OO_PS4_TOOLCHAIN=/path/to/PS4Toolchain
./scripts/build_ps4.sh Release
```

The direct makefile is the canonical packaging recipe. CMake's `PKGI_ENABLE_PS4_TOOLCHAIN=ON` mode delegates to that same recipe. Required SDK tools, expected outputs, manual install flow, and known runtime gaps are listed in [PS4_BUILD.md](PS4_BUILD.md) and [ON_DEVICE_USAGE.md](ON_DEVICE_USAGE.md).

---

## 2. Native Linux Host Build (Development, Testing & Headless Verification)

### Prerequisites (Ubuntu 24.04)

```bash
sudo apt-get install -y cmake ninja-build pkg-config libsdl2-dev libfreetype-dev libcurl4-openssl-dev libssl-dev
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
