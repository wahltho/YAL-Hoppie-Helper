# YAL handoff: optional SayIntentions UI and voice

Date: 2026-12-14. Planning only; implement in the YAL thread, not here.
Normative Helper contract: [implementation plan](SAYINTENTIONS_IMPLEMENTATION_PLAN.md).

## Scope

Standalone Helper remains usable without YAL and without the public CPDLC Lua
patch. Do not add a private-port dependency. This handoff is not a request to
change the public patch or installed X-Plane settings.
The converse is equally required: YAL works without Helper, including without
configured transport credentials. Optional Helper discovery must not block YAL
startup, unrelated modules or general settings read/save. Do not force an
installation or create missing Helper-owned refs to make a dependency appear.

## Minimal change surface

Extend the already integrated Hoppie path, rather than building a new subsystem:
two settings values (provider + separate SI key), the corresponding existing
setup-window controls, and coherent publication from existing initialization/
configuration code. Reuse existing status presentation. No HTTP client, new
transport worker, FMC changes, new settings window or broad persistence refactor
in YAL. Check save success in the existing writer/call path; no new framework.
The voice correction below is a separate narrow work item, not a prerequisite
for SI transport/FMC functionality or a mandatory YAL upgrade.

## Settings and publication

- Preserve stored `HOPPIEID` and its current validation. Add `HOPPIENETWORK`
  (`HOPPIE` default, `SAYINTENTIONS`) and separate `HOPPIESIID` (SI pilot key).
- Active SI key: 1..256 printable ASCII bytes excluding whitespace, backslash
  and both quote characters. Do not reuse the Hoppie 16-character field,
  filter keystrokes into a different key, truncate pasted input or strip spaces.
  Empty inactive credentials may be stored. Reject invalid explicit providers
  and invalid nonempty keys before save/publication with a clear not-applied
  error. Explicitly clearing an active key is allowed: durably save and publish
  the complete empty-key snapshot as blocked, so the old transport cannot remain
  armed. Show the empty-active-key validation error without hiding the change.
- Mask both credential fields focused and unfocused, with no secret logging.
  Explain that SI needs its pilot API key, not the Hoppie logon or a developer key.
- Provider/key checks concern this optional integration only. Empty unconfigured
  transport settings and missing Helper must not prevent ordinary YAL use or
  unrelated settings changes. Do not introduce global startup/save preconditions.
- Save durably before adopting/publishing settings. Current `writeSettings`
  and settings repair paths need failure handling: no runtime mutation or
  success/newSettings signal after failed persistence. Preserve unrelated settings.
- YAL owns `YAL/hoppie/network`, `si_logon`, `config_seq` and existing `logon`.
  At startup/recreation register/reset `config_seq=0` FIRST, before exposing a
  populated legacy logon. Keep legacy logon empty until desired provider is
  known; clear any retained legacy value without yielding during initialization.
  Publish seq=0, all fields, then a positive seq in one main-thread callback.
  Wrap INT_MAX to 1; reload may restart at 1. For SI publish existing `logon`
  explicitly empty while retaining stored `HOPPIEID`. Never overwrite that
  stored key with the SI key.
- Publish the complete desired snapshot immediately after successful durable
  save, including restored legacy Hoppie logon when selecting Hoppie. The Helper
  restart latch gates activation, NOT publication. Delaying publication until
  restart would incorrectly keep the previous provider/key active.
- Find, never create, Helper-owned `helper_api_version`, `active_network`,
  `config_source`, `config_state`. Capability version 1 enables the new UI;
  unknown versions fail closed for SI. Do not mistake capability for comm-ready.
  Helper registers them from plugin start to stop, including disabled state;
  validate types and bind again after plugin lifecycle changes.
- If Helper is absent/old, keep legacy Hoppie working. SI must be visibly
  unavailable and must never publish an SI key into legacy `logon`.
  If saved desired state is already SI, retain empty legacy `logon`; do not
  silently revert to Hoppie merely because the Helper is absent/old/unknown.
- Show desired settings separately from actual pinned provider/source. Autark
  prefs can override YAL; do not claim YAL's selector is then operational.
  Material provider/active-key/source changes require full X-Plane restart;
  no automatic fallback or live network switching.

## Voice correction, not a new handshake

Keep YAL ownership of `YAL/hoppie/voice_text` and `voice_seq`. Helper finds them
optionally and commits text (NUL-terminated) before seq. No new voice metadata,
acknowledgement refs or mandatory YAL upgrade for Helper FMC operation.

Treat a new sequence as a distinct event, even when text matches the preceding
request. Fix all three suppression layers narrowly for sequence-backed Hoppie
voice events:

1. `HoppieVoice` same-spoken-text 30-second guard around yal.lua:1577.
2. Same-packet 30-second guard around yal.lua:1582.
3. `commandtableentry()` pending-speech identical-text merge around yal.lua:5025,
   which currently merges even different speech keys. Carry a typed event
   identity and exempt only distinct Hoppie sequence events, not general speech.

Preserve legacy `poll_count` fallback deduplication and ordinary speech queue
deduplication. Rebinding/reload must baseline an existing voice sequence rather
than replay old text. Rapid overwrites before YAL reads remain best-effort;
without ACK this interface cannot guarantee lossless/exact-once speech.
Weather voice indicates Helper publication, not accepted FMC storage.

## Acceptance tests owned by the YAL thread

- YAL without Helper and without either key starts, runs its unrelated features,
  and saves general settings normally. Missing/old/disabled Helper only affects
  optional transport availability; later binding does not require restarting YAL.
- Old settings migrate to Hoppie without losing the key; invalid explicit new
  settings never silently normalize into Hoppie. Save/read/repair failure tests.
- Old/no Helper, v1, unknown API, autark override, reload, sequence reuse/wrap,
  seq=0 incomplete and delayed Helper binding. No accidental ref ownership.
  Interleave startup/ref registration with Helper ticks: a saved SI selection
  must never dispatch/pin Hoppie before its first positive complete commit.
- Invalid/pasted/maximum SI key and masking in all UI states; no key in logs.
- SI selection publishes legacy logon empty; switching back restores stored
  Hoppie projection immediately after durable save while actual network
  activation remains blocked until restart. Active-key clear publishes a
  committed blocked snapshot and invalidates the previously armed transport.
- Two distinct received same-text events yield two queued speech events;
  direct-response plus suppressed poll echo yields one. Multiple events before
  speech executes must not merge. Legacy/general speech dedupe stays unchanged.
- Verify logging coupling separately: do not advertise a new debug-level toggle
  or fix an unrelated logging defect as part of this provider contract.

Current source anchors: `data/modules/Custom Module/settings.lua`,
`windows/setup.lua`, `yal.lua` (`initDataref`, `P.readconfig`, `HoppieVoice`,
`commandtableentry`). Verify exact current paths/lines in that thread before edits.
No YAL source, preferences or release was changed while preparing this handoff.
