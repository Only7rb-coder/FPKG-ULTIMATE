# Security Audit — zip_extractor.cpp & goldhen_manager.cpp

## 1. Unsafe world-writable chmod on plugin files (High)
- **File:** src/core/zip_extractor.cpp / src/goldhen/goldhen_manager.cpp
- **Lines:** 304-306 (zip_extractor), 998-1000 (goldhen_manager)
- **Description:** `::chmod(out_path.c_str(), 0777)` applied unconditionally after atomic write.
- **Impact:** Any local user can overwrite `.prx`/plugin binaries → arbitrary code execution / privilege escalation.
- **Root Cause:** Hard-coded 0777 with no permission validation or configurability.
- **Fix:** Use `chmod(0644)` (or `0755`) or expose a `chmod_prx_777` flag defaulting to false; guard with extension check.

## 2. Path traversal via ZIP entries (High) — two spots
- **File:** src/core/zip_extractor.cpp
- **Lines:** 217-223 (directory entry mkdir_p), 225-229 (unsafe path block + fs::mkdir_p(fs::join_path(dest_dir, dir_rel))), 266-267 (out_path = join_path(dest_dir, rel); fs::mkdir_p(parent)), 297 (atomic_write_file).
- **Description:** `is_safe_relative_path()` rejects "..", ".", null, drive letters, but does NOT verify the *resolved* final path stays inside `dest_dir`. Symlink attacks or crafted ".." entries slip through.
- **Impact:** Attacker-controlled ZIP entry writes files outside extraction root (ZIP slip).
- **Root Cause:** Component-level checks run before filesystem join; no post-join canonicalization (`realpath`/`starts_with`).
- **Fix:** After `fs::join_path`, resolve `realpath(out_path)` and assert it begins with `canonical(dest_dir)/`; reject otherwise.

## 3. Unbounded memory read of ZIP (Medium)
- **File:** src/core/zip_extractor.cpp
- **Lines:** 327-332 (read_file_bytes(zip_path, raw, 128ULL*1024*1024))
- **Description:** Reads entire archive into memory up to 128 MB per call without size ceiling.
- **Impact:** OOM from maliciously large ZIP.
- **Root Cause:** No max-file-size gate before allocating `buf(expected_size)`.
- **Fix:** Return error if `raw.size() > MAX_ZIP_SIZE` (e.g., 100 MiB) before allocation.

## 4. TOCTOU race in toggle_plugin_enabled (Medium)
- **File:** src/goldhen/goldhen_manager.cpp
- **Lines:** 414-446
- **Description:** Reads `target` under `mu_` (419-426), releases `mu_`, then calls `set_plugin_enabled_in_ini(target.filename, next_state)` which re-acquires `mu_` (437). Concurrent mutation between release and re-acquire causes stale state.
- **Impact:** Plugin enable/disable may silently fail or get lost.
- **Root Cause:** `mu_` released before internal lock.
- **Fix:** Hold `lock(mu_)` across the whole function body; refactor `set_plugin_enabled_in_ini` to take ownership of the lock.

## 5. Static CRC table data race (Medium)
- **File:** src/core/zip_extractor.cpp
- **Lines:** 33-51 (crc32_update static table + `initialized` bool)
- **Description:** `static uint32_t table[256]` and `static bool initialized = false` are written/read without synchronization.
- **Impact:** Undefined behavior / race when `crc32_update` called concurrently (e.g., multiple threads extracting same buffer).
- **Root Cause:** Non-atomic static initialization flag.
- **Fix:** Wrap init in `std::call_once(std::this_thread::local_thread())` or make table a `constexpr` array computed once at namespace scope.

## 6. World-writable chmod on standalone plugins (High)
- **File:** src/goldhen/goldhen_manager.cpp
- **Lines:** 1005-1007 (chmod 0777 for .prx on non-Windows)
- **Description:** Same unsafe 0777 chmod on downloaded standalone PRX files.
- **Impact:** Code execution / privilege escalation.
- **Root Cause:** Hard-coded 0777.
- **Fix:** Change to `0755`/`0644` or disable entirely.

## 7. Forged central-directory sizes / ZIP64 handling (Low–Medium)
- **File:** src/core/zip_extractor.cpp
- **Lines:** 145-147 (reject unsupported ZIP64 sentinel values), 236-241 (byte-budget check), 253 (payload_off vs size), 280 (bounded zlib decode).
- **Description:** Explicitly rejects ZIP64 archives (total_entries==0xFFFF etc.) but allows forged uncompressed sizes; budget check uses declared `uncomp_size` rather than actual decompressed payload.
- **Impact:** Malformed archives rejected correctly, but forged "size" fields could pass some checks and lead to truncation errors.
- **Root Cause:** Design choice to not support ZIP64; budget enforcement based on declared size.
- **Fix:** Enforce budget using actual `payload.size()` after decompression; ensure `expected_size`/`uncomp_size` match real output.

## 8. Thread-safety gaps in async updaters (Medium)
- **File:** src/goldhen/goldhen_manager.cpp
- **Lines:** 1131-1183 (update_all_plugins_async, update_single_plugin_async, install_60fps_preset_async, etc.)
- **Description:** Multiple public async methods spawn a worker thread under `worker_mu_` and use separate mutexes (`prog_mu_`, `task_running_`). However:
  - `toggle_plugin_enabled` reads target under `mu_`, releases it, then calls `set_plugin_enabled_in_ini` which re-locks `mu_` → TOCTOU (see #4).
  - `crc32_update`'s static table is shared across threads (see #5).
  - Progress callbacks stored in std::function copies may be mutated by other threads.
- **Impact:** Data races on plugin state, progress, and shared options.
- **Fix:** Centralize all mutations under a single lock per operation; avoid holding external locks while calling functions that re-acquire them.

---
**Files inspected (not edited):** 
- src/core/zip_extractor.cpp (+ include/pkgi/core/zip_extractor.hpp)
- src/goldhen/goldhen_manager.cpp (+ include/pkgi/goldhen/goldhen_manager.hpp)
