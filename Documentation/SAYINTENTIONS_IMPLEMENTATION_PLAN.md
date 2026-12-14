# SayIntentions implementation contract

Status: design contract implemented in unreleased source; focused offline tests
and independent implementation review completed. Not provider/simulator-qualified.
Date: 2026-12-14. Baseline: Helper 2.2. Suggested first candidate: 2.3b1.
Execution evidence: [implementation tests](SAYINTENTIONS_IMPLEMENTATION_TESTS.md).

## 1. Scope and compatibility boundary

- Add selectable SayIntentions (SI) transport to the standalone Helper.
- Support unchanged upstream Zibo first. The public CPDLC/ACARS Lua patch is
  optional, not bundled, detected as a prerequisite, or required for weather.
- Qualify LevelUp separately against its actual shipped consumer and, separately,
  with the public patch. Similarity to Zibo is not sufficient test evidence.
- The neighboring private C++ port is a source reference only. There is no
  runtime dependency, companion-plugin requirement or code change in that repo.
- YAL is optional. Its settings and voice improvements belong in another thread;
  see [the handoff](SAYINTENTIONS_YAL_HANDOFF.md).
- Optionality is bidirectional: YAL also runs without Helper. Missing Helper
  must not gate YAL startup, unrelated features or general settings operations.
  Only this optional transport integration is unavailable; no install is forced.
- YAL extends its existing Hoppie integration, not its architecture: selector,
  separate key and coherent config publication. No YAL HTTP backend, new global
  settings framework or new FMC protocol is needed. The narrow voice correction
  is separate and does not gate SI transport/FMC operation.
- Preserve existing plugin signature, Hoppie dataref names and status strings.
  New configuration/status refs are additive. Hoppie stays the default.
- Preserve Hoppie transport semantics, SIM weather and updater functionality.
  No automatic provider fallback, including on invalid credentials or outages.
- The initial phase was documentation only. The subsequent user Go authorizes
  isolated Helper source implementation, independent review and focused offline
  tests, including test-executable builds. Product/plugin builds, installed
  settings changes, deployment, commit, push, release and live provider/simulator
  traffic remain separate gates, not authorized by that Go.

Baseline weather uses the existing `SERVER/inforeq` -> `acars/info` interface.
This is bounded, best-effort compatibility, not a new correlated FMC protocol.
The Helper cannot see hidden Lua cancellation, request role or timer ownership.
It therefore cannot guarantee role-correct storage after an unobserved reset,
instant Lua consumption, reliable stock multi-ICAO progression, or exact-once
voice. These are explicit limits, not grounds for making the Lua patch mandatory.
A future typed consumer protocol may improve them but is outside this baseline.

## 2. Provider interfaces and validation

Production endpoints are fixed HTTPS constants, not preferences:

| Purpose | Endpoint |
| --- | --- |
| Hoppie ACARS | `https://www.hoppie.nl/acars/system/connect.html` |
| SI ACARS | `https://acars.sayintentions.ai/acars/system/connect.html` |
| SI weather | `https://portal.sayintentions.ai/api/mep/getWX` |

SI ACARS uses the existing Hoppie form protocol with the pilot API key as
`logon`. SI weather is GET with separately percent-encoded `key` and `icao` query
parameters. Read only the requested `metar` or `atis` JSON field; do not expose
`taf` as a new feature. The documented API has one ATIS, not separate departure
and arrival products. No developer application secret is needed.
Sources: [SI ACARS documentation](https://kb.sayintentions.ai/api/kb/articles/integrate-with-sayintentions-ai-acars-cpdlc),
[SI weather documentation](https://kb.sayintentions.ai/api/kb/articles/weather-api),
public article versions 4 and 2, respectively, checked 2026-12-14.

SI key grammar: 1..256 bytes, printable ASCII `0x21..0x7e`, excluding backslash,
single quote and double quote. Reject whitespace, non-ASCII, embedded NUL,
truncation and malformed dataref reads; do not strip or silently repair input.
An empty inactive key may be stored; an empty active key blocks dispatch.
Keep the existing Hoppie key rules. Never reinterpret one provider's key as the
other's. Read full dataref values with checked length, allowing at most one final
NUL and no bytes after it, instead of relying on the current truncating reader.

## 3. Configuration API v1

YAL owns these writable refs; Helper only finds and reads them:

| Ref | Type | Meaning |
| --- | --- | --- |
| `YAL/hoppie/network` | data/string | `HOPPIE` or `SAYINTENTIONS` |
| `YAL/hoppie/si_logon` | data/string | SI pilot key |
| `YAL/hoppie/config_seq` | int | 0 = incomplete; positive = committed snapshot |
| `YAL/hoppie/logon` | existing string | legacy Hoppie projection; empty for SI |

YAL publishes in one main-thread callback: set `config_seq=0`, write all fields,
then commit a positive sequence. Increment the previous positive sequence;
wrap `2147483647` to 1. Recreated refs may restart at 1. The sequence is not a
globally unique session ID. Persist settings successfully before publishing.
On startup/recreation, v1 YAL MUST register/reset `config_seq=0` before exposing
any populated legacy `logon`. Keep that legacy projection empty until desired
provider selection is known, then publish the full snapshot and positive commit.
Do not yield between discovering a retained legacy logon and clearing it during
reinitialization. An arbitrary Helper discovery delay is not a substitute for
this ordering; genuine old YAL remains supported through its legacy interface.
Publish the complete DESIRED snapshot immediately after a successful durable
save, even when the pinned Helper will require a restart. Restart gates network
activation, not desired-state publication. Explicit credential clear is allowed
as a durable blocked snapshot: publish the empty active key with a positive
commit, rather than retaining the previous live key. A committed sequence means
complete, not necessarily operationally valid. Invalid nonempty user input is
rejected before save/publication with an explicit not-applied error.

Helper owns these read-only refs:

| Ref | Type | Values |
| --- | --- | --- |
| `YAL/hoppie/helper_api_version` | int | 1; capability, not readiness |
| `YAL/hoppie/active_network` | data/string | empty until pinned; then actual pinned provider |
| `YAL/hoppie/config_source` | data/string | `NONE`, `YAL`, `PREFS` |
| `YAL/hoppie/config_state` | data/string | states below |

Register Helper-owned refs at XPluginStart and unregister at XPluginStop; keep
them present while disabled. Never create missing YAL-owned refs. Validate
required dataref types before reading; a partial/wrong-type v1 surface is not
legacy compatibility. Require an int-capable sequence and data-capable strings.
YAL treats these Helper-owned refs as optional discoveries. Absence, disable or
an unsupported API is a transport capability state, not a fatal YAL condition.
Do not add a general requirement for a configured/nonempty Hoppie or SI key.
Keep the existing unconfigured YAL use case and retry optional binding later.

`WAIT_CONFIG`: no complete valid source yet, or temporarily unreadable bindings.
`INVALID`: selected source is definitively invalid. `READY`: valid configuration,
not a promise of `comm_ready`. `WAIT_REBIND`: previously valid YAL bindings lost.
`RESTART_REQUIRED`: pinned material configuration changed; sticky until restart.
`DISABLED`: plugin disabled, unless the sticky restart state takes precedence.
State precedence: RESTART_REQUIRED, DISABLED, INVALID, WAIT_REBIND, WAIT_CONFIG,
READY. Existing communication status/error refs keep their existing meanings.

Re-resolve optional configuration refs independently of core bridge readiness.
Read sequence before and after the full snapshot; require the same positive
value. Compare full snapshots even when the sequence is unchanged, so reload
with sequence reuse cannot preserve stale keys. Track a local binding generation.
Partial new refs or sequence 0 must never fall back to legacy Hoppie. Once a v1
surface was observed, its disappearance cannot downgrade to legacy mode.
Legacy YAL is allowed only if its actual legacy logon ref exists and no new
configuration surface has ever been observed in this Helper lifetime.

## 4. Standalone preferences and downgrade safety

Path: `Output/preferences/YAL_HoppieHelper.prf` in the X-Plane installation.
Canonical provider fields:

```ini
network=SAYINTENTIONS
hoppie_logon=stored-hoppie-key
si_logon=stored-si-key
logon=
```

For `network=HOPPIE`, mirror `hoppie_logon` into `logon`. For SI, explicitly
write an empty `logon=`: omitting it allows older Helpers to fall back to YAL's
Hoppie key. The stored Hoppie key is retained only in `hoppie_logon`.
Old files without `hoppie_logon` retain legacy `logon` behavior. When the new
field exists, it is authoritative; reject a conflicting Hoppie alias and never
fall back from an explicitly empty active key. Reject duplicate provider/key
fields, unknown explicit providers and malformed active values.

Select one whole source, never mix keys between sources. Preserve existing
autark activation by legacy logon/debug/poll/callsign keys; new provider/key
keys also select autark, including invalid values. Updater/window-only prefs
must not select autark. Autark prefs take precedence over YAL transport fields;
the existing separate debug precedence remains unchanged.

Classify paths before reading: definitely absent, readable regular file
(including a valid regular-file symlink), or invalid/read failure. A directory,
broken symlink, permission/read failure or incomplete read is not an absent
file. Selected invalid prefs block transport, not fall back to YAL. Preserve
the last known source while a transient read failure is being resolved.

Migrate only on explicit provider settings save, not on load or updater-window
position save. There is no new Helper settings UI prerequisite; manual prefs
work without YAL. Both the provider serializer and existing window-position
writer must use checked full reads and same-directory atomic replacement,
preserve unrelated fields, and report failures without changing runtime config.
Reject symlink/nonregular write targets or staging leaves; readers may still
follow valid file symlinks. Restrict newly created secret files to the current
user where supported. Never package preferences or user keys.

## 5. Lifecycle and provenance

Pin `(source, provider, selected credential)` immediately before the first
authorized network dispatch. Configuration validation may happen before pinning.
Any committed material change after pinning, including active-key clear or
source change, invalidates jobs and latches `RESTART_REQUIRED`. Do not switch
live, silently revert or automatically fall back. Inactive-key/debug edits and
identical reloads are nonmaterial. A temporary binding/read failure suspends;
an identical valid snapshot can resume. Actual prefs deletion is a source
transition, not permission to fall back after pinning.
Evaluate complete committed desired changes before readiness validation, so an
empty active key cannot preserve the old armed transport. Before any pin, such
a complete empty-key snapshot is INVALID and dispatch stays blocked. Invalid
externally published committed values likewise suspend/invalidate old work;
they must not be interpreted as permission to keep dispatching the last key.

The pin and restart latch survive ordinary runtime reset and Disable/Enable.
Operationally require a full X-Plane restart for provider/key/source changes.
Do not claim enforcement across full binary unload/reload: process-lifetime
persistence is outside this contract. Hot plugin replacement is unsupported.

Each job/result/inbound entry carries immutable provider, source, credential
identity, callsign, aircraft/lifecycle generation, binding/config generation,
transport generation and request ID. Keep secrets in owned job memory, not in
diagnostic identities. Callsign or aircraft changes invalidate old work and
require a fresh bootstrap poll; they do not require a provider restart.

Main-thread tick order is mandatory:

1. Observe configuration, pending callsign changes, aircraft/lifecycle events,
   outbox publications and weather supersession; apply invalidations.
2. Admit eligible snapshots with the current dispatch gate.
3. Drain results, checking provenance again before any state/mailbox effect.
4. Deliver eligible queued non-weather inbound traffic with the same checks.

No worker calls SDK/dataref functions. All network job kinds use one admission
gate; `comm_ready=false` alone must not block bootstrap polls. Disabled/invalid
config, missing identity, power prerequisites and stale generations do block.
ACARS sends retain the existing comm-ready prerequisite. Legacy SI weather
also requires comm-ready at admission and final publication; otherwise retire
the observed weather request without HTTP/publication. This avoids knowingly
publishing into a consumer gated off by communication readiness, but cannot
prove all hidden FMC gates are open. Bootstrap/recovery polls remain eligible.
Stale results must not clear outboxes, establish readiness, change backoff,
update counters or reach inbox/voice.

## 6. SI outgoing mailbox ownership

Hoppie keeps its existing completion/clear/retry policy. SI uses explicit
takeover to remove completion-time same-value ABA races:

1. Read a complete structured tuple, or a valid legacy `send_queue` only when
   all structured fields are empty. Partial structured fields block raw fallback.
2. If both representations are occupied, report ambiguity and dispatch neither;
   do not guess that equal text is a mirror or two distinct messages.
3. Reserve capacity and construct an immutable envelope on the main thread.
4. Recheck and clear only the captured physical representation, confirm empty,
   and only then expose its job to the worker in the same non-yielding callback.
5. Preflight writability before clearing. If clearance or its checked readback
   fails, retain the failed snapshot, report FAILED_NOT_SENT and never dispatch
   or replay it. Recovery requires a checked empty boundary. Only an unambiguous
   matching partial remainder may be retired; an unknown full envelope is not
   erased. Later completion never clears this mailbox.

At startup or identity rearm, wait for an observed empty outgoing boundary
before taking SI ownership. Do not send or erase an already occupied unknown
mailbox. Emit a throttled fixed diagnostic; a normal aircraft/session reset
must establish the empty boundary. This protects hot-start stale envelopes.
After confirmed takeover, a later identical publication is a distinct request.
Mailbox clear means accepted by Helper, not accepted/delivered by the provider.

Bound queues to one waiting ACARS send and one waiting weather request, plus
one active network operation. When the ACARS waiting slot is full, leave the
outgoing publication untouched, remembering its first observation. Do not
continuously reconstruct it. Unsupported/malformed SI requests and weather
rejected for inbox busy are consumed/retired by the same checked main-thread
clear procedure, without HTTP, so they cannot restart indefinitely.

Due polls have priority; otherwise alternate waiting sends/weather. No updater
job may block networking. On an observed new weather publication, invalidate
the older weather request/result, request cancellation, and replace only the
waiting weather slot. Count waiting time against its original deadline.
Observe supersession before delivering results, even if admission is blocked.

SI POST failures after possible submission are `OutcomeUnknown`, terminal,
and not automatically replayed. Explicit rejection is terminal too. Log a fixed
diagnostic without claiming delivery. A later physically new publication may
be sent. Do not implement payload-based quarantine/deduplication of new sends.

## 7. Weather adapter without a Lua dependency

Recognize only `to=SERVER`, `type=inforeq` and these complete packet grammars:

| Packet | SI field | Intent retained locally |
| --- | --- | --- |
| `METAR ICAO` | `metar` | METAR |
| `VATATIS ICAO`, `ICAO_D`, `ICAO_A` | `atis` | generic / departure / arrival |
| `IVAOATIS ICAO`, `ICAO_GND`, `ICAO_APP`, `ICAO_TWR` | `atis` | original suffix |

Here `ICAO` is exactly four uppercase ASCII letters. Permit outer ASCII
whitespace only; after trimming require the shown single-space grammar.
Strip only the listed suffix for the SI query. Do not send weather via SI's
ACARS endpoint or infer VATSIM/IVAO fallback from the legacy packet spelling.
Other `SERVER/inforeq` forms fail locally with a fixed unsupported-request error.
SIM weather is untouched. Hoppie weather and its suffix fallback stay unchanged.

Use a 15-second monotonic absolute deadline starting at first main-thread
observation of this publication, including queue time. Never refresh it while
the physical tuple remains unchanged. This is a Helper deadline, not proof of
the earlier Lua timer deadline. HTTP gets only the remaining budget.

Weather admission/publication requires a wholly idle inbound interface:
`poll_queue`, all structured `poll_message_*` fields and the pending non-weather
inbox are empty, and no competing completed ACARS inbound message is awaiting
publication. Handle the normal clear handshake first so consumed metadata can
be reset. Partial/contradictory inbox state is busy, not available.
At delivery recheck deadline, provider/callsign/aircraft/generations, latest
observed weather request and full inbox availability. On failure, terminally
discard with a sanitized reason. Do not overwrite or defer weather.

Implement a separate `TryPublishWeather` decision path that bypasses
`QueueInboundMessage`, pendingInbox and raw frame extraction. Construct an
explicit `InboundMessage` with `origin=response`, `from=acars`, `type=info`.
Then use the SAME final mailbox/voice publisher as normal inbound traffic.
No independent voice write, borrowed poll metadata or separate weather voice
queue. Final publication updates all structured fields, the canonical raw/JSON
mailbox representation, clear flag and count coherently in one callback.
Only publish voice if BOTH optional YAL voice refs resolve with the required
writable types. Missing/partial voice capability must not increment a sequence
against stale text. Write NUL-terminated voice text first and sequence last.
For weather, `msg.raw` is exactly the normalized enveloped packet, serialized
by the existing JSON wrapper; it is not reconstructed as a Hoppie frame and
never fed back through a Hoppie-frame extractor. Specifically, `packet=raw`
including labelled NoData, and `poll_queue` is
`{"response":"<JSON-escaped raw>"}`, escaped exactly once. Neither field may
pass through BuildInboundMessage(s), ParseHoppiePayload or ExtractHoppieFrames,
including for validation/round-trip tests. Frame-shaped weather remains literal
report text, not a way to create FROM/TYPE or a new message.

Strictly decode the complete JSON object, maximum depth 16. Validate UTF-8,
escapes and surrogate pairs; reject NUL, trailing content, malformed numbers,
duplicate `metar`/`atis`/`taf` keys and wrong selected-field types. Missing/null/
blank selected field is typed `NoData`; unknown fields are parsed/skipped
boundedly. METAR must identify the requested station after optional METAR/SPECI
and COR tokens. Do not invent ATIS station validation unavailable in the API.

Normalize decoded display text deterministically: CR/LF/tab, `@`, `$`, ASCII
controls other than NUL, DEL, and each non-ASCII codepoint become a space;
collapse whitespace and trim. NUL is an error, not stripped. Preserve printable
ASCII punctuation, especially METAR `/`. Do not concatenate words around
removed formatting. Reject an empty normalized report as NoData.
Use a fixed informational envelope for BOTH successful kinds:
`EDDF METAR REPORT <text>` or `EDDF ATIS REPORT <text>`.
For NoData publish only the corresponding fixed `EDDF ... REPORT UNAVAILABLE`.
Never synthesize `THIS ATIS IS NOT...` or discovery/fallback lists for SI.
The fixed third token prevents payload text from producing legacy fallback
prefixes. The full effective text must neither equal LOGON/LOGOFF control
strings nor begin with `PROCEED`; verify this after stock normalization.

Decoded selected text limit is 16384 bytes before normalization; final packet
limit is 1536 ASCII bytes INCLUDING the envelope. Also require the fully
serialized `poll_queue` representation plus its NUL to fit 2047 bytes, matching
the current Helper read boundary. Reject oversized output, never truncate a
report. Verify actual consumer round-trip in tests before publication.
Transport/protocol/station/size failures produce only fixed diagnostics and
the existing Lua timeout, not fabricated weather or an ATC clearance. NoData
is a labelled informational outcome, not a valid meteorological report.
Weather outcomes never establish ACARS readiness or affect its failure counter.

### Legacy limits to retain in acceptance evidence

Stock Lua starts its timer before Helper observation and routes INFO using
mutable `receive_msg` and station state. A can finish after Lua times out and
starts B, but before Helper sees B. Observable fences cannot eliminate that
trace. Lua can also delay consuming an already published mailbox. Do not clear
an owned-by-consumer published reply merely because a later request appears.
Stock successful multi-ICAO METAR progression has an independent `receive_msg`
gate; the Helper cannot repair it through HTTP. Record the observed baseline,
do not claim a full FMC lifecycle fix. The optional public patch is a separate
consumer qualification case, not an assumption that closes these limits.

## 8. Transport and worker contract

Separate the networking worker, jobs, flags and completion queue from updater
scan/copy work. Preserve updater semantics; do not add overlapping updater
mutation workers. The unrelated existing updater Disable/Enable overlap risk
is not fixed or certified by this transport design.
Network lifecycle: Queued -> Admitted -> Running -> Terminal -> Quiescent.
Synchronize admission with invalidation immediately before transport entry.
Invalidation blocks unadmitted work; cancellation after admission is best-effort
and cannot retract bytes already sent. One terminal report per job, no detach.
Join every worker/controller and await callback quiescence before plugin unload
or global HTTP cleanup. Ordinary Disable may retire busy workers, but retired
work retains its handle and is joined before reuse/unload. Change stop flags
under the mutex used by the condition-variable predicate, then notify, so idle
wait entry cannot lose a shutdown wakeup.

Bounds: total HTTP 15 seconds, connect at most 10 seconds, earlier job expiry
wins; ACARS body 262144 bytes, weather body 65536 bytes, read chunks <=16384.
Use overflow-safe accumulation: exact bound accepted, first extra byte rejects
the entire result. No partial result publication. Request identity encoding;
reject unsupported Content-Encoding. SI redirects are disabled, TLS peer/host
verification required. Failure to set a required option is fatal, not ignored.

Windows uses an asynchronous WinHTTP controller. Only the controller issues
operations or closes handles; callbacks enqueue status and wake it. Account for
inline/reentrant callbacks. Allow one pending operation per handle, and await
both function return and callback before the next operation. Cancellation
wakes the controller and closes once no WinHTTP call is executing. Buffers and
callback context survive through HANDLE_CLOSING and callback quiescence.
Expiry prohibits success and initiates cancellation; do not claim plugin unload
is guaranteed to finish at exactly 15 seconds.
Sources: [WinHTTP concurrency](https://learn.microsoft.com/en-us/windows/win32/winhttp/concurrency-in-winhttp),
[handle lifetime](https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttp-winhttpclosehandle).

macOS/Linux use libcurl with NOSIGNAL, TLS verification, total timeout and
progress cancellation. Verify asynchronous DNS support before claiming bounded
DNS cancellation; [NOSIGNAL documentation](https://curl.se/libcurl/c/CURLOPT_NOSIGNAL.html).
Compile success is not native transport/callback proof.

SI ACARS parser outcomes: AcceptedAck, AcceptedMessages, Rejected,
InvalidProtocol, HttpFailure, TransportFailure, Cancelled, Expired.
Accept only complete `ok` (case-insensitive ACK) or `ok {FROM TYPE {PACKET}}...`
responses with balanced, individually extracted frames and no trailing junk.
Treat `error {...}` as application rejection even for HTTP 200. Arbitrary
HTML/JSON/raw SI text cannot establish comm-ready. Preserve Hoppie's intentional
raw direct-info exception; the SI weather decoder is not such an exception.
Plain ACK never reaches inbox, pendingInbox or voice. Preserve consuming
send-response -> next-identical-poll echo suppression; do not suppress distinct
same-text sends or consecutive polls. Preserve existing ACARS backoff/NO_COMM,
fast-poll window and 20-second post-successful-send poll timing.

Diagnostics use fixed codes, HTTP status and nonsecret request/generation IDs.
Never log credential, URL/query, form body, raw weather JSON, server error body
or malformed response content at ANY debug level. Redact even if a server echoes
the key. Parsed normal ACARS wire logging must not expose a credential reflected
in a message; apply selected-secret redaction before any diagnostic sink.

## 9. Implementation work packages

1. Add provider/config immutable types and pure parsers/serializer, preferably
   `src/HoppieConfig.h/.cpp`; retain C++17 and stable public interfaces.
2. Extract bounded SI JSON decoder into `src/SiWeatherJson.h/.cpp` from the
   independently reviewed neighboring `zibomod/datalink_weather_json.inc` as
   reference, not a runtime include. Add Helper normalization/envelope limits.
3. Introduce injectable `HttpRequest/HttpResult` adapter plus platform backends
   in `src/HoppieHttp*`; keep fixed production endpoints outside preferences.
4. In `src/YAL_hoppiehelper.cpp`, integrate config resolver, generation gate,
   SI takeover, weather scheduler and isolated networking worker. Reorder
   FlightLoopCallback; add provenance checks through final ApplyInboxMessage.
5. Harden LoadHelperConfig/UpdateAutarkConfig and WriteUpdateWindowPos together.
   Register only Helper-owned additive refs; optional YAL voice refs stay YAL-owned.
6. Add actual implementation/SDK-mock and stock-consumer tests, wire them into
   CMake/CTest and repository CI, then update README, INSTALL and the ACARS guide
   for optional YAL, manual SI settings, restart and honest weather limits.
7. Give the separate YAL thread its handoff. No public Lua patch change is on the
   critical path. A future correlated weather protocol needs its own proposal.
   Keep the YAL patch local to existing settings/setup/publication paths; do not
   turn this into a new transport layer or broad settings/UI refactor. Optional
   voice fixes are a separate work item, not an SI integration prerequisite.

## 10. Required tests and release gates

The implementer owns automated tests; the user need not manually exercise this
matrix. Missing provider/native/simulator evidence must be stated, never
replaced by a mock-based claim. All fixtures must be credential-free.

| ID | Mandatory coverage |
| --- | --- |
| C1 | Old YAL + old prefs Hoppie baseline; updater-only prefs not autark; standalone SI without YAL; YAL handoff verifies normal YAL without Helper or configured credentials |
| C2 | Source precedence; absent/directory/broken symlink/read failure/full-read failure; duplicate/unknown fields; empty active key |
| C3 | v1 interleaved registration/startup: seq=0 before populated legacy logon, no dispatch until positive commit; incomplete/lost/reused sequence, changed-key reload, inactive-key edit, no legacy downgrade |
| C4 | Save failure leaves runtime unchanged; atomic/staging failures; updater-position save preserves provider keys and compatibility alias |
| C5 | Old Helper reading canonical SI file cannot reach either stored Hoppie key or YAL fallback; no settings in package |
| L1 | Every job kind invalidated before admission, during callback and after completion; config/callsign/aircraft before drain |
| L2 | Disable/Enable pin retention, restart latch, identical rebind resume; admitted bytes not claimed retractable; all workers joined |
| O1 | Startup occupied boundary, structured/raw ambiguity/partial fields, failed clear, full queue, FIFO/fairness, same tuple after empty is new |
| O2 | Ambiguous SI POST no replay, explicit rejection, new identical user send allowed, completion cannot clear a later envelope |
| A1 | Plain ok/OK, error on HTTP 200, nested/chained frames, trailing junk/HTML/JSON, ACK never fills inbox/voice |
| A2 | One consuming cross-origin echo suppressed; distinct same-text sends/polls retained; post-send clock starts at result; backoff regression |
| W1 | All packet/suffix forms, invalid stations/suffixes, unsupported inforeq, SIM/Hoppie unchanged; SI never queries other providers |
| W2 | Complete strict JSON, UTF-8/escapes/depth/duplicates/types; missing/null/blank; station mismatch; body/text/serialized bounds at N-1/N/N+1 |
| W3 | Busy structured/raw/pending/completed inbox at admission/delivery; no WX pendingInbox; metadata/count/voice commit coherent |
| W4 | Deadline from first observation including wait, expiry/cancel/supersession/callsign/aircraft/config result; no deadline renewal |
| W5 | Stock actual INFO parser with LOGON ACCEPTED, LOGOFF, CONTROLLER TERMINATED CPDLC, PROCEED DIRECT TO, formatting/NUL and fallback-shaped texts; no session/direct-to mutation |
| W6 | Sequential identical METAR, METAR then ATIS, busy delivery, delayed Lua consume, hidden timeout/reissue and stock multi-ICAO trace; distinguish supported guarantees from inherited limits |
| V1 | No YAL works; absent optional voice refs safe; text NUL then seq; publication is best-effort, not accepted-storage ACK |
| H1 | Windows native callback reentrancy, close/cancel races, buffers, chunk/limit/error cases and quiescent unload |
| H2 | Native curl DNS/connect/TLS/read expiry/cancel, option errors/redirects/encoding; local fixtures not real pilot traffic |
| R1 | Entire existing and new repository suite, three native/cross builds with exact artifact provenance, full package/manifest/checksum tests |

W2/W3 must assert decoded JSON `response` equals the structured packet, including
literal `{OTHER cpdlc {LOGOFF}}` weather text. Test packet sizes 1535/1536/1537
and serialized sizes 2046/2047/2048 INCLUDING NUL independently. Oversized
serialization must leave mailbox, count and voice unchanged even when packet
size fits. These limits are rejection boundaries, not truncation targets.

Tests must execute actual Helper code through injected transport/clock/SDK
seams, not a separately rewritten algorithm. Use the actual unchanged .35 Lua
consumer and actual public-patch variant with pinned fixture hashes. Require
fixture availability for qualification: optional skip behavior is not a pass.
Use authorized external source roots instead of redistributing the complete
upstream Lua file as a test fixture. Publish small original synthetic inputs
and hashes/receipts, not third-party source or credentials.
Patch startup tests already support `CPDLC_STARTUP_REQUIRED=1`; record every
executed/skipped/not-proven case. Qualify actual LevelUp separately.

Release retains packageId `wahltho.yal-hoppiehelper`, installScope
`xPlaneInstallation`, supportedProducts `zibo-737ng` and `levelup-737ng`, stable/
beta channels, sizes/SHA-256 and no user settings. Install target remains
`Resources/plugins/YAL_HoppieHelper`. Existing release 2.2 is not overwritten.
Suggested 2.3b1 is a future beta, not a version change in this task.

Use external build root `/Users/wahltho/dev/YAL Hoppiehelper/`: macOS universal
arm64/x86_64, Linux x86_64, Windows x86_64. Retain a receipt linking pinned
source revision/hash, toolchain/SDK, architecture, built hash and staged hash
for each binary. Current packaging validates source/README versions but cannot
prove committed binaries match them. Existing CI packages binaries; adding
tests does not by itself add source builds. Checksums prove asset integrity,
not binary provenance or simulator behavior.
Build/deploy/commit/push/release and authenticated provider/simulator tests are
separate authorization gates. Keep both local and remote X-Plane on Hoppie
until explicitly instructed otherwise.

## 11. Source evidence and review record

Primary integration anchors in the current Helper:
`LoadHelperConfig`, `UpdateAutarkConfig`, `WriteUpdateWindowPos`, `PostForm`,
`WorkerLoop`, `ClearOutboxForCompletedJob`, `DrainResults`,
`QueueInboundMessage`, `DeliverQueuedInboxIfEmpty`, `ApplyInboxMessage`,
`RefreshDataRefs`, `FlightLoopCallback`, and plugin lifecycle callbacks.

Stock baseline reviewed at
`/Users/wahltho/dev/Zibo Mod/Original/Zibo Mod Original/B738X_XP12_4_05_35/plugins/xlua/scripts/B738.a_fms/B738.a_fms.lua`:
weather timer/request queue around 124565, INFO dispatch 124989, METAR request
gate 124676, METAR completion 125907, session controls 125915, display direct-to
interpretation 126891. The optional public patch lives in neighboring
`X-Plane-Zibo-LevelUp-737NG-CPDLC/src/cpdlc_dual_shared.lua` and
`src/cpdlc_dual_protocol.lua`.
See [review closure](SAYINTENTIONS_REVIEW.md) for design review decisions.
