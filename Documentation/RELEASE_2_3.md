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
| `win.xpl` | MinGW GCC 15.2.0, x86_64, WinHTTP | 1541565 | `e0dbc35e5e174d09a36c11c4dd01de9da7bfb68e34e024051400bf868b26d3e7` |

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
```

The reviewed config/HTTP/weather module hashes remain those recorded in the
[implementation receipt](SAYINTENTIONS_IMPLEMENTATION_TESTS.md). The main source
changed only its version/description after that receipt. CMake additionally
corrects Linux linking, links Threads and supports a native test scratch root.

Final local qualification:

- macOS Debug: 9/9 CTest targets pass.
- macOS ASan/UBSan: 9/9 pass, including actual plugin SDK mocks and the unchanged
  original .35 Lua consumer (44 scenarios, 321 checks).
- Linux amd64 container: 7/7 pass, including actual plugin SDK mocks. Preference
  tests use the native `/tmp` filesystem, not Docker's timestamp-rounding macOS
  bind mount: 22 groups, 735 checks, 0 skipped.
- All 3 existing packaging tests pass; the packager verifies the full archive,
  both supported products, sizes and SHA-256 values.
- Independent implementation reviews completed with reported findings closed.

These are not simulator or live Hoppie/SI acceptance tests. Native Windows
WinHTTP runtime, actual LevelUp/public-patch consumer qualification and audible
voice acceptance remain open. The legacy FMC weather interface cannot guarantee
correlation across hidden resets or fix stock multi-ICAO progression.

## Distribution

The package retains `wahltho.yal-hoppiehelper`, `xPlaneInstallation`, Zibo and
LevelUp product IDs, stable/beta support, file sizes/hashes and no preferences
or credentials. Install target: `Resources/plugins/YAL_HoppieHelper`.

Version 2.3 is a new Stable release; 2.2 is not overwritten. Publish the ZIP,
text manifest, JSON manifest and checksum file from the committed deploy files.
MTK uses the published GitHub tool-release manifest; no MTK application change
or new catalog approval is required for this existing optional tool entry.

Before publication, the exact published MTK 0.34.4 Core loaded live catalog
2.0.16 and provisioned/installed 2.2 for all four platform selections, with both
product filters present (29 checks). After publication, verify anonymous asset
digests and actual production selection/provisioning plus `UpdateAvailable`
from a real 2.2 disposable installation on all four selections. Record that
publication evidence separately rather than treating GitHub latest as proof.
