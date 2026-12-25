# Testing & Verification Report — PKGi+ Ultimate

## 1. Automated Test Suite (`pkgi_tests`)

All 11 test cases compile and run under both `Release` and `Debug` host configurations via `ctest --output-on-failure`:

| Test Case | Requirement Covered | Verified Result |
|---|---|---|
| `sha256_nist_vectors` | FIPS 180-4 SHA-256 empty, `"abc"`, streaming multi-block, constant-time compare | **PASS** |
| `url_validator_security` | Valid HTTP/HTTPS, rejects `file://`/`javascript:`/`ftp://`/credentials/CRLF/spaces/`/../`/loopback, safe filename sanitization | **PASS** |
| `json_parser_fpkgi_schema_and_duplicates` | Live FPKGi `{"DATA": {...}}` schema, duplicate fingerprint suppression, bad-scheme skip, malformed value skip, missing-metadata defaults | **PASS** |
| `json_parser_extended_16_metadata_fields` | All 16 optional content metadata fields parsed cleanly | **PASS** |
| `json_parser_invalid_json_recovery` | Empty, truncated, HTML, and unknown-root payloads rejected safely without crash | **PASS** |
| `json_parser_large_catalog_10000_entries` | 10,000-entry JSON stress benchmark (`yyjson`) | **PASS (~59 ms)** |
| `catalog_first_time_install_and_builtin_sources` | Zero-setup presence of all 11 verbatim `FPKGi-Catalog-Hub` URLs | **PASS** |
| `catalog_sync_crash_resistant_cache_and_offline_mode` | Live HTTP sync, search/sort/favorites/recently-viewed, **working cache preserved when server returns corrupt JSON**, full offline restart from disk cache | **PASS** |
| `download_manager_full_lifecycle_resume_retry_and_sha256` | Embedded POSIX HTTP/1.1 server: standard download + SHA-256 pass, SHA-256 mismatch rejection & deletion, mid-stream network drop → automatic retry + HTTP `206` resume, live Pause → HTTP `206` Resume, Cancel + `.part` cleanup, `statvfs` insufficient-storage rejection | **PASS** |
| `controller_circular_deadzone_math` | DualShock 4 analog inner/outer deadzone normalization | **PASS** |
| `ui_controller_navigation_and_settings_persistence` | Headless 1920×1080 app boot, Grid/List toggle, Favorites, Details modal, Options menu, all 14 categories via `R1`, Settings tab switching & theme persistence | **PASS** |

## 2. Live 11-Source FPKGi-Catalog-Hub Audit

Executed `./build/host/Release/pkgi_ultimate --sync-live --capture-screenshots ./screenshots`:

- All 11 built-in GitHub JSON endpoints synced cleanly in ~3 seconds; subsequent syncs hit **HTTP 304 Not Modified** via `ETag` conditional requests in < 0.2 seconds.
- Live indexed counts observed: `games` = **766** valid entries (103 upstream entries with unencoded raw spaces in URLs were safely rejected by strict RFC 3986 validation without crashing), `homebrew` = **24**, `DLC` = **5**, remaining 8 feeds currently empty `{"DATA": {}}` upstream.
- Cover artwork downloaded asynchronously via `ImageCache` and rendered at 1920×1080 (`screenshots/01_catalog_grid.png` through `07_debug_logs.png`).

## 3. PS4 On-Hardware Verification Notes & Honest Environment Limitations

Because this cloud sandbox runs Ubuntu 24.04 Linux without a physical PlayStation 4 console attached:

- **Verified in sandbox**: Full OpenOrbis PS4 SDK v0.5.4 compilation (`clang++-18 --target=x86_64-pc-freebsd12-elf`), dynamic linking against all OpenOrbis PS4 stubs (`libSceHttp`, `libSceSsl`, `libSceNet`, `libSceNetCtl`, `libScePad`, `libSceFreeType`, `libSceUserService`, `libSceVideoOut`, `libSceAudioOut`, `libSceSysmodule`, `libSDL2`), FSELF conversion (`4f 15 3d 1d`), and signed PKG creation (`7f 43 4e 54`) verified with `PkgTool.Core pkg_listentries`.
- **Requires physical PS4 hardware (firmware 5.05–11.00+ with homebrew package installer)**: Installing `IV0000-PKGI90001_00-PKGIULTIMATE0000.pkg` via USB/Package Installer, confirming live DualShock 4 Bluetooth input via `libScePad`, and confirming TLS handshake behavior against your firmware's root CA bundle (if legacy PS4 firmware lacks a modern CA, toggle **Settings → Network → TLS Certificate Verification → PS4 Compat**).
