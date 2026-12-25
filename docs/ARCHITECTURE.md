# Architecture Specification — PKGi+ Ultimate

## 1. Layered Module Layout

```
include/pkgi/ & src/
├── core/         types, logger, crypto (FIPS 180-4 SHA-256), fs_utils (atomic I/O + statvfs), url_validator
├── catalog/      builtin_sources (11 FPKGi URLs), json_parser (yyjson), catalog_manager (sync/offline/query)
├── net/          http_client (PS4 libSceHttp/libSceSsl + host libcurl dual backend)
├── download/     download_manager (async multi-queue, HTTP 206 Range resume, retry, SHA-256 check)
├── storage/      settings_manager, local_database (atomic JSON state & cache), image_cache (lazy LRU)
├── input/        input_manager (libScePad DualShock 4 + circular deadzone + host keyboard mirror)
└── ui/           theme, renderer (1920x1080 SDL2 + FreeType2 glyph cache), virtual_keyboard, app
```

## 2. Threading & Concurrency Model

- **Main UI Thread (60 FPS target)**: Owns the `SDL_Window`, `SDL_Renderer`, FreeType2 glyph cache, and `SDL_Texture` lifecycle. Never blocks on network I/O or disk-heavy image decoding.
- **Catalog Sync Thread**: Runs background single-source or full 11+ source synchronization via `HttpClient`. Validates untrusted JSON completely in memory before calling `LocalDatabase::save_catalog_cache()` atomically and swapping the in-memory `entries_by_uid_` / `uids_by_category_` index under `std::mutex`.
- **Download Worker Pool**: Fixed worker count (`1..4`, default `2`) pulling queued tasks via `std::condition_variable`. Supports cooperative pause/cancel via per-task `std::atomic<bool>` checked on every HTTP write chunk.
- **Image Cache Pool**: 2 background workers fetching missing cover artwork (`max 4 MB`), decoding via `stb_image`, and bilinear-downscaling to `<= 320x320` RGBA before queuing decoded pixels for main-thread `SDL_Texture` upload (`pump_uploads(renderer, max_per_frame = 3)`).

## 3. Memory & PS4 Resource Discipline

| Resource | Bound / Strategy |
|---|---|
| Decoded Cover Textures | Bounded LRU cache (`max 48 SDL_Texture*` in RAM, downscaled `<= 320x320` ≈ `<= 19 MB` worst case) |
| FreeType2 Glyph Cache | Bounded hash map (`<= 2400` glyphs, automatic flush on overflow) |
| Remote JSON Payload | Hard byte cap (`max_catalog_json_mb`, default `16 MB`, configurable `4–64 MB`) |
| Cover Art Payload | Hard byte cap (`4 MB` per image) + configurable disk cache quota (`max_image_cache_mb`) |
| Virtualized Viewport | Grid & List views calculate visible row slice `[first_row, last_row]` in `O(1)` — smooth even with 10,000+ entries |

## 4. Untrusted Input & Crash-Resistance Guarantees

1. **URL Validation (`UrlValidator`)**: Accepts strictly `http://` and `https://`, rejects control bytes, raw whitespace, embedded credentials (`user:pass@`), path traversal (`/../`), and loopback/RFC 3986 invalid hosts by default.
2. **Schema & Duplicate Hardening (`JsonCatalogParser`)**: Supports both FPKGi `{"DATA": {"<url>": {...}}}` maps and extended `{"items": [...]}` arrays across all 16 metadata fields. Skips individual malformed entries without aborting valid siblings. Deduplicates by normalized URL and `(content_id, name, version, file_size)` fingerprint.
3. **Cache Immutability on Failure**: Remote payloads are parsed and validated **before** touching disk. Any network error, HTTP `4xx/5xx`, or malformed JSON preserves the last known good cached catalog and marks the source `UsingCache` (`Offline Cache Mode`).
4. **Atomic Persistence (`fs::write_file_atomic`)**: Every settings file, database state file, and cached catalog is written to `<path>.tmp`, flushed via `fsync()`, and swapped into place via POSIX `rename()`.
5. **Download Integrity (`DownloadManager`)**: Streams into `<dest>.part`, enforces `statvfs` free-space reserves before starting, verifies expected `SHA-256` (constant-time hex comparison) when provided, and deletes corrupt `.part` files on mismatch rather than promoting them.

## 5. Platform Integration Status

| Subsystem | PlayStation 4 (`__PS4__`) | Linux Host (`!__PS4__`) |
|---|---|---|
| Rendering | SDL2 window/surface/software renderer; requires a compatible SDL2 build in the OpenOrbis toolchain. Not hardware-validated. | Native SDL2 hardware/software renderer (supports `SDL_VIDEODRIVER=dummy`) |
| Typography | OpenOrbis FreeType interface (`ORBIS_SYSMODULE_FREETYPE_OL`, `<proto-include.h>`); runtime loading is unverified. | System FreeType |
| Networking / TLS | Guarded `libSceNet` / `libSceNetCtl` / `libSceSsl` / `libSceHttp` backend; target API and TLS behavior need console testing. | `libcurl` + OpenSSL |
| Controller Input | Currently SDL joystick/controller events; no direct `scePadReadState` implementation. | `SDL_GameController` + keyboard map |
| Persistent Root | `/data/pkgi_ultimate` | `$HOME/.pkgi_ultimate` or environment override |
| Bundled Assets | `/app0/assets` | `./assets` or `--asset-dir` |
| Package install | User installs completed PKGs through the console package installer; the app does not invoke an installer API. | Not applicable |

This table intentionally describes the implementation in the source rather than planned APIs. See [PS4_BUILD.md](PS4_BUILD.md) and [ON_DEVICE_USAGE.md](ON_DEVICE_USAGE.md) for the unverified portions and a hardware test checklist.
