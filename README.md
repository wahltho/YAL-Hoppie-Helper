# YAL Hoppie Helper (C++)

This helper provides the HTTP POST layer for Hoppie ACARS and feeds the
`hoppiebridge/*` datarefs used by the Zibo and LevelUp 737NG aircraft.
It installs X-Plane-wide under `Resources/plugins/YAL_HoppieHelper`.

YAL integration is optional. Autark mode works without YAL.
Conversely, YAL does not require this helper.

## SayIntentions

Version 2.3 includes optional SayIntentions ACARS/CPDLC transport and
METAR/ATIS adaptation through the existing aircraft datarefs. Neither YAL nor
the public CPDLC Lua patch is required. Hoppie remains the default; there is no
automatic fallback between providers. Configure SI through the standalone
preference file as described in [INSTALL.md](INSTALL.md).

Provider selection/key changes require a full X-Plane restart. Weather uses
the existing best-effort FMC interface, not
a new request-correlated protocol; see [test status](https://github.com/wahltho/YAL-Hoppie-Helper/blob/r2.3/Documentation/SAYINTENTIONS_IMPLEMENTATION_TESTS.md).

Docs:
- Install and deploy: `INSTALL.md`
- Complete Zibo ACARS/CPDLC setup, including the optional LevelUp FANS CDU
  patch: `ACARS_CPDLC_GUIDE.md`
- Build instructions: `BUILD.md`
- Offline developer tests: `Documentation/SAYINTENTIONS_IMPLEMENTATION_TESTS.md`

Releases are built, tested and packaged locally from committed deploy artifacts,
then uploaded with the GitHub CLI. Each release provides a ZIP, text manifest,
JSON manifest and SHA-256 checksum file. GitHub Actions are not used.

Local builds are configured to use `/Users/wahltho/dev/YAL Hoppiehelper/` as the build root so the source tree can stay in iCloud without putting CMake build directories there.

Current plugin version: 2.3
