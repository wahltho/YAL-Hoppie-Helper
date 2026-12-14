# YAL HoppieHelper 2.3

## Changes

- Optional SayIntentions ACARS/CPDLC transport and METAR/ATIS adaptation.
- Separate Hoppie/SI credentials and checked configuration publication, with
  restart required after a provider or active-key change.
- Bounded HTTPS operations, cancellation and isolated networking; checked SI
  outgoing ownership and stale-result protection.
- Hoppie stays the default. YAL and the public CPDLC/ACARS Lua patch remain
  optional. Configure SI using the preference-file instructions in INSTALL.md;
  a YAL settings UI extension is separate work.
- Linux no longer links local SDK stub libraries; SDK symbols resolve in X-Plane.
  Reference: [official linking instructions](https://developer.x-plane.com/article/building-and-installing-plugins/).
- Mac universal arm64/x86_64 binary explicitly targets macOS 12.0 and newer.

## Build and verification

Built locally on 2026-12-14 from the release commit's source. Build outputs live
under `/Users/wahltho/dev/YAL Hoppiehelper/release-2.3/`, outside the source tree.
No installed simulator or provider configuration was changed.

| Artifact | Toolchain | Bytes | SHA-256 (build = repo deploy) |
| --- | --- | --- | --- |
| `mac.xpl` | AppleClang 21.0.0, macOS SDK 27.2, system curl, universal | 798024 | `d5be9938b5652f50981ef2f7a20dde39ac58f1959917b5fef14fffbfd2e207db` |
| `lin.xpl` | Ubuntu 22.04 amd64, GCC 11.4.0, curl 7.81.0 | 405664 | `0f452ad6be2942d3db463ad782465c8db63e90d838e2e5b13c538c930db0d6b6` |
| `win.xpl` | MinGW GCC 15.2.0, x86_64, WinHTTP | 1541565 | `236aecd213305da5ba37baf46f0ece43dd174bd7f0d0ad0413db3020b7e8abaa` |

Linux container image:
`sha256:76ebd2bafbfb7da7f29de6a388ecdc9b1a2f364eef7ea036eca14bab699ce208`.
Linux/Windows binaries were stripped with the matching toolchain's
`strip --strip-unneeded` before staging. All platform exports/imports and binary
architectures were inspected; Linux has no SDK dependency or build-path RUNPATH.
Mac links system libraries and the X-Plane frameworks, not Homebrew libraries.

Source anchors (SHA-256):

```text
1355e5ed9ecc2f9eb9d03d590904e6b1639ec1d7aa4e7cc4c9a9c5117aba1316  src/YAL_hoppiehelper.cpp
f882361a4d9715d510248c8017e30ca94908e47d968859bafd7cd29ab4f15ba9  CMakeLists.txt
48ec43c2f093d34e6e4a1ee9a291189163200aae6c766102b49dd3a2f71a23bc  CMakePresets.json
9264b30ac2ea8e3ec5a9a51d479e32f0f31e6b6995bfeae608e6088d1fe5e1b9  src/HoppieConfig.cpp
afd83118f433d9b24a614345ddca99385a743c9afede04aff51400bf37c95c51  src/HoppieConfig.h
```

The reviewed HTTP/weather module hashes remain those recorded in the
[implementation receipt](SAYINTENTIONS_IMPLEMENTATION_TESTS.md). The main source
changed only its version/description after that receipt. CMake additionally
corrects Linux linking, links Threads and supports a native test scratch root.
Windows preference replacement additionally retries transient access/sharing
conflicts at most eight times, with target revalidation before each attempt.
Own Windows file reads/writes are serialized to prevent metadata handle races;
external access/sharing conflicts still use the bounded retry/failure policy.
Persistent locks still fail closed, remove the owned stage and preserve the
original file; the native Windows regression explicitly verifies this.

Final local qualification:

- macOS Debug: 9/9 CTest targets pass.
- macOS ASan/UBSan: 9/9 pass, including actual plugin SDK mocks and the unchanged
  original .35 Lua consumer (44 scenarios, 321 checks).
- Linux amd64 container: 7/7 pass, including actual plugin SDK mocks. Preference
  tests use the native `/tmp` filesystem, not Docker's timestamp-rounding macOS
  bind mount: 22 groups, 735 checks, 0 skipped.
- Local Windows 11 Parallels VM: all 3 x86_64 test executables pass (MinGW build,
  Windows on ARM x64 emulation). Configuration: 17 groups, 649 checks; 1 skipped
  symlink-capability group because this VM does not permit symlink creation.
  Weather: 148699 checks; HTTP pure/preflight: 46 checks, no network traffic.
  The configuration regression passed 20 consecutive local Windows runs.
- All 3 existing packaging tests pass; the packager verifies the full archive,
  both supported products, sizes and SHA-256 values.
- Independent implementation reviews completed with reported findings closed.

These are not simulator or live Hoppie/SI acceptance tests. Live Windows
WinHTTP request/callback behavior, actual LevelUp/public-patch consumer qualification and audible
voice acceptance remain open. The legacy FMC weather interface cannot guarantee
correlation across hidden resets or fix stock multi-ICAO progression.

## Distribution

Builds, tests and packaging run locally only. GitHub Actions workflows were
removed and disabled; publication uses the GitHub CLI/API and local artifacts.

The package retains `wahltho.yal-hoppiehelper`, `xPlaneInstallation`, Zibo and
LevelUp product IDs, stable/beta support, file sizes/hashes and no preferences
or credentials. Install target: `Resources/plugins/YAL_HoppieHelper`.

Version 2.3 is published as a new [Stable release](https://github.com/wahltho/YAL-Hoppie-Helper/releases/tag/r2.3);
2.2 was not overwritten. The ZIP, text manifest, JSON manifest and checksum file
were generated locally from release commit
`67ac1c92da5b7165c07084ff1685198804b6b930` and uploaded using the GitHub CLI.
MTK uses the published GitHub tool-release manifest; no MTK application change
or new catalog approval is required for this existing optional tool entry.

Before publication, the exact published MTK 0.34.4 Core loaded live catalog
2.0.16 and provisioned/installed 2.2 for all four platform selections, with both
product filters present (29 checks). After publication, all four assets were
downloaded anonymously and checked against the local bytes, GitHub digests and
checksum file. The downloaded ZIP/manifest passed package verification again.

The published MTK 0.34.4 Core then passed 77 checks against the live catalog and
release: both product filters, Stable selection of 2.3, actual provisioning,
`UpdateAvailable` from an installed published 2.2, Update, Current, payload
hashes, unowned-file preservation and Restore. All four platform selections
were exercised on macOS with disposable installation fixtures, not a simulator.
See the [publication receipt](RELEASE_2_3_PUBLISHED.json) for asset hashes,
production Core identity and retained evidence references.
