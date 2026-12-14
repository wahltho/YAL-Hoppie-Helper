# SayIntentions concept review closure

Date: 2026-12-14. This is design review, not execution evidence.
Three independent review lanes: transport/lifecycle, Lua consumer, YAL/API.
Normative decisions: [implementation plan](SAYINTENTIONS_IMPLEMENTATION_PLAN.md).
The later authorized source implementation, independent implementation review
and executed offline results are recorded in [the test receipt](SAYINTENTIONS_IMPLEMENTATION_TESTS.md).
Historical statements below describe the preceding design-only phase.

## Revised baseline

The user explicitly rejected assuming installation of the public CPDLC Lua
patch. Any earlier proposal making a typed weather request/ACK channel or a new
voice handshake mandatory is superseded. The first implementation targets the
unchanged upstream mailbox. The optional patch is a separate consumer test.
YAL changes remain a separate thread. No private-port runtime dependency exists.
Optionality also applies in reverse: YAL must keep running without Helper or
transport credentials. Its patch is a small extension of existing Hoppie
settings/publication, not a new backend or general settings refactor. Voice
deduplication is separate and does not gate SI/FMC integration.

## Findings and closure decisions

| Review concern | Binding decision | Tests |
| --- | --- | --- |
| Weather request ownership absent from legacy Lua API | Explicit best-effort scope; no claim of hidden cancellation/role ownership; future typed protocol optional | W4, W6 |
| Earlier Lua timer versus later Helper observation | 15 s Helper deadline includes queue time; document remaining hidden reset/reissue trace | W4, W6 |
| Busy inbox causes stale weather to arrive with later ATIS | Weather bypasses pendingInbox; full busy predicate, terminal discard, shared final publisher only | W3, W6 |
| Stock INFO can interpret session controls/direct-to/fallback text | Fixed station/kind/REPORT envelope, consumer-aware normalization and actual Lua tests | W2, W5 |
| Unsafe same-value completion clear / ABA | SI immutable takeover + confirmed empty before dispatch, no completion clear; Hoppie unchanged | O1, O2 |
| Ambiguous SI POST retried automatically | Terminal OutcomeUnknown after possible submission, no replay; physical new publication allowed | O2 |
| Startup/partial/dual outbox ambiguity | Require initial empty boundary; partial structured blocks raw; dual occupied blocks both | O1 |
| Old result beats callsign/config change | Observe invalidations and weather supersession before draining; provenance through final inbox/voice | L1, W4 |
| Config/key mixing and unsafe downgrade | Whole-source selection, atomic v1 publication, explicit empty legacy SI alias, fail closed | C1-C5 |
| Optional integration becomes a YAL dependency or rewrite | Missing Helper/keys cannot block ordinary YAL; reuse existing Hoppie settings/publication; voice fix separate | C1 and YAL tests |
| Early legacy ref during new-YAL startup pins wrong provider | Register/reset seq=0 before exposing populated legacy logon; explicit interleaved-startup test | C3 |
| Desired settings withheld until restart leave old transport armed | Publish desired snapshot immediately after durable save; active-key clear commits blocked state; restart gates activation only | C3, L1 |
| Settings read failure mistaken for missing | Classify file kinds, checked full read and atomic writers including updater position writer | C2, C4 |
| Worker can dispatch after invalidation | Synchronized admission, bounded cancellation, retained/joined handles, callback quiescence | L1, L2, H1, H2 |
| Updater blocks weather timer | Dedicated networking worker with bounded queues; updater semantics not broadly rewritten | O1, W4 |
| Windows timeout/close/callback hazards | Asynchronous controller, per-handle serialization, context lifetime through final close | H1 |
| HTTP success mistaken for protocol success | Typed complete-grammar outcomes, strict weather decoder, health separation | A1, W2 |
| Secrets reflected in diagnostics | No raw failure/URL/body logs, selected-secret redaction, fixed diagnostic codes | C2, A1, H1, H2 |
| New same-text voice still suppressed | Separate YAL handoff covers both 30 s guards AND pending speech merge; no new ACK prerequisite | V1 and YAL tests |
| Package hashes falsely prove binary/source match | Three-platform source/toolchain/build/stage hash receipt plus unchanged manifest contract | R1 |
| Consumer fixtures silently skipped | Required qualification fixtures and executed/skipped/not-proven receipt | W5, W6, R1 |

## Evidence boundary

Source inspection and public API/OS documentation informed these decisions.
Reviewers accepted the revised compatibility direction with the explicit legacy
limits; they did not approve provider behavior or simulator operation.
No product tests, native platform runs, builds, live provider requests or
simulator trials were performed in this design phase. Required tests describe
future work, not results. No install or runtime configuration was changed.

## Final bounded review result

| Independent lane | Final design verdict | Closure |
| --- | --- | --- |
| Transport / lifecycle / mailbox | GO in reviewed scope | Startup marker ordering and immediate desired-state publication clarified; no remaining reported blocker |
| Lua consumer / weather | GO with documented legacy limits | raw=packet, exactly-once JSON escaping, no frame re-entry, independent caps and no-side-effect rejection frozen |
| YAL / configuration / voice | GO in reviewed scope | Active-key clear and startup ordering closed; bidirectional optionality and small existing-integration patch confirmed |

These are source/design reviews, not independent runtime tests. The concept is
ready for implementation under the stated baseline limits. Future execution
must satisfy the plan's qualification gates; a design GO does not authorize a
release or prove provider/FMC correctness.

Documentation checks passed: ASCII/trailing whitespace and relative links for
all three documents; tracked product/build/packaging/docs/deploy paths unchanged
against HEAD. Helper source, CMake, packager and packaging-test SHA-256 values
also matched the pre-design snapshot. The local handoff remains gitignored.
The pre-existing untracked `.github/scripts/__pycache__/` was left untouched.
