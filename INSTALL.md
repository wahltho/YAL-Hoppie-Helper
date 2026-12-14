# Install Guide

## Requirements
- X-Plane 12
- Zibo Mod or LevelUp 737NG
- YAL plugin (optional if using autark mode)
- Hoppie logon code or SayIntentions pilot API key
- macOS 12 or newer for the universal Mac binary

## Install
1) Create the plugin folder:

```
X-Plane 12/
  Resources/
    plugins/
      YAL_HoppieHelper/
        64/
```

2) Copy the platform binary into `64/`:
- macOS: `mac.xpl`
- Linux: `lin.xpl`
- Windows: `win.xpl`

(Use the staged files from `deploy/YAL_HoppieHelper/64` after a build. The active CMake build directories live outside the repo at `/Users/wahltho/dev/YAL Hoppiehelper/`.)

For the complete Hoppie's ACARS account, Zibo EFB, CDU, METAR/ATIS, CPDLC and
voice setup, continue with `ACARS_CPDLC_GUIDE.md`.

## Usage (YAL mode)
- Logon is read from `YAL/hoppie/logon`.
- Callsign is supplied by the aircraft FMC via `hoppiebridge/send_callsign`.
- The helper sets `hoppiebridge/comm_ready` and `laminar/B738/HBDR_ready`.

## Autark Mode (optional)
Transport preference keys in `Output/preferences/YAL_HoppieHelper.prf` select
autark mode. An updater/window-position-only file does not. Autark transport
settings take precedence over YAL transport settings; existing debug dataref
precedence is unchanged. No YAL or public Lua patch installation is required.

Supported keys:
- `logon=` (legacy Hoppie key; explicitly empty for SI)
- `network=HOPPIE` (default) or `network=SAYINTENTIONS`
- `hoppie_logon=` (new authoritative Hoppie key; preserves the inactive key)
- `si_logon=` (separate SI pilot key)
- `debug_level=` (0-3, optional)
- `poll_fast=` (optional; forces fast polling when truthy)
- `callsign=` (optional; applied if empty or previously set by prefs)

Example:
```
logon=YOURHOPPIELOGON
debug_level=2
poll_fast=1
callsign=DLH123
```

Remove the transport keys/file to disable autark mode. Restart X-Plane after
changing provider, active key or transport configuration source; live switching
is blocked after first dispatch. Aircraft identification checks still apply.

## SayIntentions

Available from version 2.3. Configure:

```ini
network=SAYINTENTIONS
hoppie_logon=YOUR_STORED_HOPPIE_CODE
si_logon=YOUR_SI_PILOT_API_KEY
logon=
```

Keep the final `logon=` explicitly empty. This prevents an older Helper from
using the retained Hoppie key or falling back to YAL's Hoppie configuration.
To select Hoppie again, use `network=HOPPIE` and mirror `hoppie_logon` into
`logon`, then restart X-Plane. Never put the SI key in the legacy Hoppie field.

Use the SI pilot key from the SI portal, not a developer secret. Keys are not
trimmed or shortened: SI accepts 1..256 printable ASCII bytes without spaces,
backslash or quote characters. An empty active key blocks transport. Invalid
files/configuration never cause automatic fallback to another provider.

Keep using the aircraft's existing network METAR/ATIS requests; the Helper
maps recognized requests to SI weather. SIM weather is unchanged. SI supplies
one applicable ATIS; departure/arrival suffixes do not imply distinct products.
Busy/expired weather is discarded rather than queued for a later request.
The unchanged Lua interface cannot guarantee correlation across hidden request
resets or repair existing multi-ICAO progression limitations. YAL voice is
optional and best-effort; YAL settings UI enhancements are separate work.

## Troubleshooting
- Check `Log.txt` for lines starting with `[YAL HoppieHelper]`.
- Ensure avionics are on and the callsign/logon are set.
- Increase debug level (YAL dataref or pref file) if needed.

## Uninstall
Remove `X-Plane 12/Resources/plugins/YAL_HoppieHelper`.
