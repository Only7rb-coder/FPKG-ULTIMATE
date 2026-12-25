# Code Audit & Hardening Report — PKGi+ Ultimate

This document records the full audit of the C/C++17 codebase, prioritized by severity, with the exact locations and remediations applied.

## Critical

| # | Location | Issue | Fix |
|---|---|---|---|
| C1 | `src/core/zip_extractor.cpp` (DEFLATE path) | `stbi_zlib_decode_noheader_malloc()` grows its output buffer without a ceiling; a ZIP with a forged `uncomp_size` can OOM/trigger signed-int overflow. `comp_size` cast to `int` could be negative. | Replaced with `stbi_zlib_decode_noheader_buffer()` writing into a buffer sized exactly to the bounded `uncomp_size`; added CRC-32 verification, local/central header name consistency checks, encrypted/ZIP64 entry rejection, and `INT_MAX` guards. |
| C2 | `src/download/download_manager.cpp` (`run_task`, `cancel`) | `cancel_requested` was checked only inside HTTP callbacks; cancelling while `Verifying` (SHA-256) or before `rename()` was ignored, allowing a cancelled download to be promoted to `dest_path` as `Completed`. | Added `ActiveControl::stop_requested`, cooperative chunked SHA-256 hashing that checks the stop flag, and a final cancel/pause check immediately before promotion. |
| C3 | `src/download/download_manager.cpp` (`enqueue`, `run_task`) | Unchecked `min_free_space_mb * 1024 * 1024` and `file_size + reserve` overflow could bypass the storage check; `max_response_bytes = 0` allowed an untrusted server to fill the disk indefinitely; `.part` at/above expected size could be promoted on an empty 416/206 response. | Saturating arithmetic helpers + settings clamps; bounded HTTP response to remaining declared size + 4 MiB slack (or 8 GiB hard cap); pre-emptive truncation of stale `.part`; `Content-Range` start validation; exact final size check before hashing/promotion. |
| C4 | `src/net/http_client.cpp` (libcurl backend) | `CURLOPT_FOLLOWLOCATION` followed arbitrary redirect protocols/targets (`file://`, loopback, credentials) with no URL validation, bypassing the security policy enforced by the PS4 backend. | Explicit redirect loop with `UrlValidator` applied to every hop, protocol restrictions to `http,https`, relative `Location` resolution, and per-hop header/progress reset. |
| C5 | `src/catalog/catalog_manager.cpp`, `src/goldhen/goldhen_manager.cpp` (async launch) | `sync_running_`/`task_running_` was cleared inside the worker lambda before the thread exited, so a new async call could assign to a still-joinable `std::thread` → `std::terminate`. | Join existing thread under a dedicated mutex *before* exchanging the running flag and spawning a new thread; added `GoldHenManager::worker_mu_`. |

## High

| # | Location | Issue | Fix |
|---|---|---|---|
| H1 | `src/storage/settings_manager.cpp` | `yyjson_doc` leaked on malformed `settings.json`; `min_free_space_mb` had no upper bound. | Free document and revert/save defaults on parse or root-type errors; clamp `min_free_space_mb` to `[16, 65536]`. |
| H2 | `src/core/url_validator.cpp` | Authority parsing accepted `host:80:90`, `+80`, non-ASCII bytes, and malformed IPv6; path traversal checks missed trailing `/..` and mixed-case `%2e%2E`; loopback list missed `0.0.0.0` and `[::]`. | Strict port digit parser, reg-name/IPv6 validation, ASCII-only check, component-wise traversal check (case-insensitive), expanded loopback list. |
| H3 | `src/catalog/json_parser.cpp` | `strtoull()` wrapped negative size strings (`"-1"` → `UINT64_MAX`); out-of-range `double` → `uint64_t` was UB; unbounded yyjson allocations. | Strict decimal digit parser with overflow checks, finite double clamping, `YYJSON_READ_BIGNUM_AS_RAW`, and a bounded `yyjson_alc` wrapper. |
| H4 | `src/net/http_client.cpp` (PS4) | Partial `init()` leaked net/SSL contexts; ignored `sceNetInit`/`sceNetCtlInit` returns; no receive timeout; `sceNetTerm()` omitted in shutdown. | Full rollback on init failure, checked return codes, `sceHttpSetRecvTimeOut()`, symmetric `sceNetTerm()`. |
| H5 | `src/net/http_client.cpp` (host) | Global `curl_global_init`/`cleanup` was not refcounted (multiple `HttpClient` instances caused UAF); redirect headers could pollute final response ETag/Content-Length. | Refcounted global curl lifetime under mutex; per-hop header reset and explicit redirect loop. |
| H6 | `src/catalog/catalog_manager.cpp` | `sync_cancel_` was never reset by `sync_all_blocking()`, permanently poisoning later syncs after a cancel; global `offline_mode_` reflected only the last source. | Reset `sync_cancel_` at start of `sync_all_blocking()`; compute `offline_mode_` from total successful sources. |
| H7 | `src/download/download_manager.cpp` | `pause()` abused `cancel_requested`; `::write` EINTR not retried; progress speed could underflow/stale-sample across retries; `supports_resume = resp.accepts_ranges \|\| true` always true; `.part` leaked on history removal. | Added `stop_requested` separation, `write_all()` with EINTR retry, per-attempt speed reset and saturating delta, accurate `supports_resume`, `.part` cleanup on history removal. |
| H8 | `src/ui/app.cpp` (`init`, `run_network_self_test`) | Init ignored `db_`/`http_` failures and leaked running threads on UI init failure; network self-test blocked the UI thread for up to 10 s. | Init checks every subsystem and calls `shutdown()` on any failure; self-test runs on a background thread and reports results on the UI thread. |
| H9 | `src/storage/image_cache.cpp`, `include/pkgi/ui/app.hpp` | `ImageCache::~ImageCache()` cleared SDL textures *after* `UiRenderer::~UiRenderer()` called `SDL_Quit()` → use-after-free on exit; directory size rescanned on every image and every settings frame. | Release textures in `ImageCache::stop()` before SDL teardown; track disk byte counter incrementally with atomics. |
| H10 | `src/core/fs_utils.cpp` | Hardcoded `/home/ubuntu/pkgi-ultimate/assets` fallback; `query_storage_info` stat'ed `/` when `data_root` missing (invalid on Windows); symlink recursion in directory size scan; unchecked `fsync`. | Portable asset lookup with `PKGI_DEFAULT_ASSET_DIR`, nearest-existing-parent `statvfs` targeting download dir, `lstat`-based non-following traversal with depth cap, checked `fsync`/`close`. |
| H11 | `src/core/logger.cpp` | `fflush()` after every log line caused heavy I/O stalls, especially on PS4; log parent dir not created. | Create parent dir in `init()`; buffered flush on Error/Warn or every 16 lines, plus explicit flush on `shutdown()`. |
| H12 | `src/ui/renderer.cpp` | UTF-8 strings were rendered byte-by-byte as Latin-1 codepoints; `draw_text_wrapped` was O(n²) in line length. | Proper UTF-8 codepoint decoder with U+FFFD fallback; incremental width tracking in wrapper. |
| H13 | Cross-platform build | POSIX-only headers/symbols (`dirent.h`, `sys/statvfs.h`, `unistd.h`, `rename`, `localtime_r`) and hardcoded `/tmp`/`/home/ubuntu` paths broke Windows builds. | Added `include/pkgi/core/win32_compat.hpp`, portable `tests/test_platform.hpp` (WinSock2 + `std::filesystem`), and vcpkg-based CMake Windows support. |

## Medium / Low

- `src/core/crypto.cpp`: verified against NIST FIPS 180-4 vectors (empty, `"abc"`, streaming multi-block, constant-time hex compare); no defects found.
- `src/catalog/builtin_sources.cpp`: 11 built-in URLs verified consistent with `get_builtin_sources_json()`.
- `src/ui/app.cpp`: `refresh_catalog_view()` now clamps scroll offsets; `main.cpp` headless demo now lands on the Debug Logs tab.
- `src/goldhen/goldhen_manager.cpp`: `resolve_github_release()` now honours `proxy_url`.
- `Makefile.ps4`: build outputs and GP4 staging are now scoped to `build/ps4/<type>` instead of polluting/overwriting files in the repository root.
- `README.md`: replaced machine-specific absolute screenshot URLs with repository-relative links; clarified that the project is a PKG *manager*, not a PKG *builder*.
