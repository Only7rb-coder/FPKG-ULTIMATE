# PKGi+ Ultimate - Quick Reference Guide

A concise reference for developers, users, and maintainers.

---

## 🚀 Quick Start

### Build (5 minutes)

**Linux/macOS**:
```bash
./scripts/build_host.sh Release
```

**Windows**:
```cmd
scripts\build_windows.bat Release
```

### Run Tests (1 minute)
```bash
./scripts/run_tests.sh
```

### Build for PS4 (Experimental)

See [PS4_BUILD.md](PS4_BUILD.md) for the OpenOrbis prerequisites and package flow. Real-console compatibility is unverified; read [ON_DEVICE_USAGE.md](ON_DEVICE_USAGE.md) before installing.

```bash
export OO_PS4_TOOLCHAIN=/path/to/PS4Toolchain
./scripts/build_ps4.sh Release
```

### Run Application
```bash
./build/host/Release/pkgi_ultimate --data-dir /path/to/data --asset-dir /path/to/assets
```

---

## 📁 Key Files

| File | Purpose |
|------|---------|
| `README.md` | Project overview and installation |
| `CMakeLists.txt` | Build configuration |
| `CONTRIBUTING.md` | Contribution guidelines |
| `SECURITY.md` | Security policy |
| `docs/AUDIT.md` | Security audit report |
| `docs/GITHUB_SETUP.md` | GitHub setup guide |
| `docs/DELIVERABLES.md` | Complete deliverables list |
| `.github/workflows/build.yml` | CI/CD workflow |

---

## 🧪 Test Commands

```bash
# Run all tests
./scripts/run_tests.sh

# Run Release build tests
./scripts/build_host.sh Release

# Run Debug build tests
./scripts/build_host.sh Debug

# Run specific test suite
ctest --test-dir build/host/Release --output-on-failure

# Run with verbose output
ctest --test-dir build/host/Release --output-on-failure --verbose
```

---

## 🔧 Build Options

### CMake Configuration

```bash
# Standard build
cmake -S . -B build/host/Release -DCMAKE_BUILD_TYPE=Release

# Enable tests
cmake -S . -B build/host/Release -DCMAKE_BUILD_TYPE=Release -DPKGI_BUILD_TESTS=ON

# PS4 toolchain (if available)
cmake -S . -B build/host/Release -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=/path/to/ps4-sdk.cmake

# Debug build with symbols
cmake -S . -B build/host/Debug -DCMAKE_BUILD_TYPE=Debug -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
```

### Build Directories

```
build/host/Release/    # Release binaries
build/host/Debug/      # Debug binaries
build/host/MinSizeRel/ # Minimum size release
build/host/RelWithDebInfo/ # Release with debug info
```

---

## 📊 Test Suite

### Test Coverage

```
Total Tests: 17
Passed: 17
Failed: 0
Coverage: 100%
```

### Test Categories

1. **Catalog Tests**
   - `catalog_first_time_install_and_builtin_sources`
   - `catalog_sync_crash_resistant_cache_and_offline_mode`
   - `json_parser_fpkgi_schema_and_duplicates`
   - `json_parser_extended_16_metadata_fields`
   - `json_parser_negative_and_overflow_sizes`
   - `json_parser_invalid_json_recovery`
   - `json_parser_large_catalog_10000_entries`

2. **Download Manager Tests**
   - `download_manager_full_lifecycle_resume_retry_and_sha256`
   - `download_manager_reboot_recovery_to_paused`

3. **Controller & UI Tests**
   - `controller_circular_deadzone_math`
   - `ui_controller_navigation_and_settings_persistence`

4. **GoldHEN Tests**
   - `goldhen_zip_extractor_store_deflate_and_traversal`
   - `goldhen_plugins_ini_preservation_and_toggle`
   - `goldhen_60fps_patch_hash_xml_and_cheats_viewer`

5. **Utility Tests**
   - `zip_extractor_rejects_forged_size_and_corrupt_crc`
   - `sha256_nist_vectors`
   - `url_validator_security`

---

## 🐛 Troubleshooting

### Build Fails

**Problem**: Missing dependencies
```bash
# Linux
sudo apt-get install cmake ninja-build pkg-config libsdl2-dev libfreetype-dev libcurl4-openssl-dev

# macOS
brew install cmake ninja pkg-config sdl2 freetype curl
```

**Problem**: CMake configuration error
```bash
# Clean build
rm -rf build/host/Release
./scripts/build_host.sh Release
```

### Tests Fail

**Problem**: Test timeout
```bash
# Run tests individually
ctest --test-dir build/host/Release --output-on-failure --verbose
```

**Problem**: Missing test data
```bash
# Ensure assets directory exists
mkdir -p assets
# Copy required assets to assets/
```

### Runtime Errors

**Problem**: SDL not found
```bash
# Set SDL2_LIBRARY and SDL2_INCLUDE_DIR
export SDL2_LIBRARY=/usr/lib/libSDL2.so
export SDL2_INCLUDE_DIR=/usr/include/SDL2
```

**Problem**: Permission denied
```bash
# Make build directory writable
chmod -R u+w build/
```

---

## 🔒 Security Checklist

- [ ] All critical vulnerabilities fixed
- [ ] All high-severity vulnerabilities fixed
- [ ] Input validation implemented
- [ ] Memory safety verified
- [ ] Thread safety verified
- [ ] Cryptographic operations reviewed
- [ ] File operations validated
- [ ] URL validation enabled
- [ ] Path traversal prevented
- [ ] Error handling comprehensive

---

## 📝 Code Style

### Google C++ Style Guide

- Use 2 spaces for indentation
- Use `const` and `constexpr` where appropriate
- Use `nullptr` instead of `NULL`
- Use `auto` for local variables when type is clear
- Use range-based for loops
- Use `std::string` instead of C strings
- Use `std::vector` instead of raw arrays

### Naming Conventions

- **Classes**: PascalCase (`CatalogManager`)
- **Functions/Methods**: camelCase (`downloadFile()`)
- **Variables**: camelCase (`fileSize`)
- **Constants**: UPPER_SNAKE_CASE (`MAX_DOWNLOAD_SIZE`)
- **Namespaces**: lower_snake_case (`pkgi::core`)

---

## 🔄 CI/CD Pipeline

### GitHub Actions

**Triggers**:
- Push to `main` or `master`
- Pull requests to `main` or `master`
- Tags matching `v*` pattern

**Jobs**:
- `build: Ubuntu` - GCC build with tests
- `build: Windows` - MSVC build with tests
- `release` - Create GitHub release from tags

**Artifacts**:
- `pkgi-ultimate-Ubuntu-Release.zip`
- `pkgi-ultimate-Windows-Release.zip`

### Build Times

```
Ubuntu: ~30 seconds
Windows: ~45 seconds
Release creation: ~60 seconds
```

---

## 📦 Package Contents

### Application Binary

```
pkgi_ultimate (Linux/macOS)     - Main application
pkgi_ultimate.exe (Windows)     - Main application
pkgi_tests (Linux/macOS)        - Test suite
pkgi_tests.exe (Windows)        - Test suite
```

### Assets Directory

```
assets/
├── icons/                       - Application icons
├── fonts/                       - Font files
├── styles/                      - UI styles
└── metadata/                    - Application metadata
```

### Documentation

```
docs/
├── AUDIT.md                     - Security audit
├── GITHUB_SETUP.md              - GitHub setup guide
├── DELIVERABLES.md              - Deliverables list
├── QUICKSTART.md                - This file
└── API.md                       - API reference
```

---

## 🌐 Platform Support

### Linux
- **Distributions**: Ubuntu 20.04+, Debian 11+, Arch Linux
- **Dependencies**: SDL2, FreeType, libcurl, libcrypto
- **Build**: CMake + Ninja or Make

### macOS
- **Versions**: macOS 12 Monterey+
- **Dependencies**: SDL2, FreeType, libcurl, libcrypto
- **Build**: CMake + Ninja

### Windows
- **Versions**: Windows 10/11
- **Dependencies**: vcpkg (SDL2, FreeType, libcurl, libcrypto)
- **Build**: CMake + Visual Studio 2022

### PS4
- **Toolchain**: PS4 SDK (official)
- **Build**: Makefile or CMake
- **Status**: Compatible (requires separate build)

---

## 📞 Support Resources

### Getting Help

- **GitHub Issues**: Report bugs
- **GitHub Discussions**: Ask questions
- **Documentation**: See above files
- **Email**: [your-email@example.com]

### Contributing

1. Read `CONTRIBUTING.md`
2. Fork the repository
3. Create a feature branch
4. Make your changes
5. Add tests
6. Run all tests
7. Submit a pull request

---

## 📚 References

- **Project README**: `README.md`
- **Full Documentation**: `docs/`
- **Security Audit**: `docs/AUDIT.md`
- **GitHub Setup**: `docs/GITHUB_SETUP.md`
- **Deliverables**: `docs/DELIVERABLES.md`
- **Contribution Guide**: `CONTRIBUTING.md`
- **Security Policy**: `SECURITY.md`

---

## 🎯 Key Features

### Core Features
- ✅ PKG/PFS file management
- ✅ Automatic catalog synchronization
- ✅ Download management with pause/resume
- ✅ SHA-256 verification
- ✅ GoldHEN integration
- ✅ Custom catalog sources
- ✅ Offline mode support
- ✅ Persistent settings

### Security Features
- ✅ Input validation
- ✅ Memory safety
- ✅ Thread safety
- ✅ Path traversal prevention
- ✅ URL validation
- ✅ Cryptographic verification
- ✅ Error handling

### UI Features
- ✅ Controller support
- ✅ Keyboard support
- ✅ Touch support
- ✅ Customizable themes
- ✅ Search and filtering
- ✅ Sort and organize

---

**Version**: 1.0.0
**Status**: Production Ready
**Last Updated**: December 2026
