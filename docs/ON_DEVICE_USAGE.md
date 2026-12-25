# PS4 on-device usage and compatibility

> **Experimental / unverified on hardware.** This guide describes the intended test flow, not a claim that every step is currently implemented or tested. Use only on a console you own and only with homebrew/content you are authorized to use.

## Compatibility status

| Component | Current status |
|---|---|
| Console | Jailbroken PS4 with GoldHEN is the intended target. No retail/stock-console support. |
| Firmware | 9.00–11.00+ is a requested target range, **not a verified compatibility range**. No firmware-by-firmware boot test matrix is available. |
| Toolchain | Makefile targets an OpenOrbis-style `x86_64-pc-freebsd12-elf` build and expects a v0.5.4-compatible SDK layout. |
| Controller | Input currently goes through SDL joystick/controller events. A direct `scePadReadState` backend and DualSense hardware certification are not present. |
| Network | `HttpClient` has a guarded `SceNet`/`SceNetCtl`/`SceSsl`/`SceHttp` path, but TLS certificate behavior and long-running transfers have not been verified on console. |
| Installer | The app downloads files; it does **not** invoke the PS4 package installer. Start installation manually from the console package installer. |
| GoldHEN | GoldHEN file management is implemented against `/data/GoldHEN`; plugin loading, patch formats and API behavior depend on the installed GoldHEN release and have not been hardware-validated. |

There is no supported firmware/GoldHEN compatibility guarantee yet. Keep GoldHEN updated only according to its own project instructions and make a backup of `/data/GoldHEN` before changing plugin or patch files.

## Install a locally built package

1. Build and verify the `.pkg` using [PS4_BUILD.md](PS4_BUILD.md). Do not transfer an ELF or GP4 file in place of the final package.
2. Copy the package to a USB drive or transfer it over FTP to a location the console can read. The USB filesystem must be supported by the console.
3. On a jailbroken console with GoldHEN active, open **Debug Settings → Game → Package Installer** (wording/location may vary by GoldHEN/firmware version) and select the package.
4. Launch **PKGi+ Ultimate** from the PS4 home screen. If startup fails, inspect `/data/pkgi_ultimate/pkgi_ultimate.log` over FTP and capture the exact firmware, GoldHEN version, and toolchain version.
5. Initially keep catalog auto-sync disabled or test with a known small catalog. Confirm that `/data` has adequate free space before downloading large files.

A fake-signed package may be installable only while the console's jailbreak/fake-package support is active. Do not expect installation on stock firmware or through Sony's retail update flow.

## Data, downloads, and recovery

- The application data root is `/data/pkgi_ultimate`; the bundled asset root is `/app0/assets`.
- The default download directory is inside the app data root. The Settings screen can select configured internal/USB locations; mount paths can differ between firmware and GoldHEN versions. Confirm the path is mounted and writable before starting a large download.
- Download state is persisted so interrupted jobs can be recovered as paused. Resume requires server support for byte ranges and a compatible partial file. Always compare the resulting file's checksum with a trusted catalog value when one is available.
- Package installation is manual. After a download completes, use GoldHEN's package installer/Debug Settings to select the downloaded PKG. The application does not silently install packages or bypass the package manager.
- The application can update files under `/data/GoldHEN` when using its GoldHEN screens. Back up those files and review plugin/patch sources before enabling anything. Plugin compatibility is the user's responsibility.

## First-run test checklist

- [ ] Package installs from Debug Settings and appears on the home screen.
- [ ] Application boots to the UI without a crash; `/data/pkgi_ultimate/pkgi_ultimate.log` is created.
- [ ] DualShock 4 navigation works for D-pad, left stick, face buttons, and shoulder buttons.
- [ ] Network state is reported accurately; HTTPS catalog sync works with certificate verification enabled.
- [ ] A small, authorized test file downloads, pauses, resumes, and survives closing/relaunching the app.
- [ ] SHA-256 mismatch is rejected when the catalog provides a known checksum.
- [ ] USB storage selection is tested only with a mounted device and adequate free space.
- [ ] Manual package installation works from the completed download path.
- [ ] GoldHEN screens are checked with a backed-up `/data/GoldHEN`; plugin and patch activation are verified separately.
- [ ] Clean shutdown/relaunch and rest-mode/power-cycle recovery are tested.

Record results by firmware, GoldHEN release, controller type, toolchain release, and the exact package commit. Until this checklist is completed on hardware, treat the PS4 build as experimental.
