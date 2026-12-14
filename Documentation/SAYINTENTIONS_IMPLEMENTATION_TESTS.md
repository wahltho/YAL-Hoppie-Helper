# SayIntentions implementation and offline test receipt

This records the pre-release implementation phase. The subsequent 2.3
build/publication task has separate evidence in [the release receipt](RELEASE_2_3.md).
The initially prepared GitHub test workflow has since been removed. All builds,
tests and packaging are local only; see AGENTS.md and BUILD.md.

Date: 2026-12-14. Status: unreleased, uncommitted source candidate.
Baseline revision: `06981187afe433f0c6e1e3a204c435c93e5646f1` (Helper 2.2).
The version remains 2.2; no new release or replacement of staged binaries.

## Scope delivered

- Standalone Hoppie/SayIntentions selection with separate credentials, checked
  whole-source configuration, atomic preference writes and restart pinning.
- Additive Helper configuration/status refs, optional coherent YAL v1 input
  and legacy Hoppie input. YAL changes are in a separate thread.
- Fixed HTTPS platform adapters with deadlines, cancellation, bounded response
  bodies, TLS verification, no redirects and sanitized diagnostics.
- Isolated networking worker; checked SI mailbox takeover, no automatic replay
  after possible submission, generation fences and complete worker joins.
- SI METAR/ATIS JSON adaptation into the existing informational FMC interface;
  weather never waits in the ordinary inbox queue. Optional voice publication
  requires both correctly typed writable YAL refs, text first and sequence last.
- Source installation documentation, focused tests and an offline CI workflow.

Neither YAL nor the public CPDLC/ACARS Lua patch is required. Conversely, YAL
does not require Helper. Hoppie remains the default; no provider fallback.
No neighboring repository, installed setting or simulator was changed.

## Executed tests

Both Debug and AddressSanitizer/UndefinedBehaviorSanitizer CTest runs passed
all **9 of 9** tests, without skipped tests:

| CTest target | Result and coverage |
| --- | --- |
| `hoppie_config` | 23 groups, 753 checks, 0 skips: legacy/new prefs, key/source rules, invalid paths, symlinks, permissions, atomic write failures and deterministic same-size in-place read mutation |
| `si_weather` | 7 groups, 148699 checks: request forms, strict JSON/UTF-8, types/duplicates/depth, normalization, station and output limits; 4000 deterministic mutated inputs |
| `hoppie_http` | 46 pure/preflight checks; no network access |
| `http_curl_mock` | 94 checks against the actual curl adapter with scripted curl calls |
| `http_winhttp_mock` | 686 checks against the actual WinHTTP controller with scripted WinHTTP calls |
| `hoppie_runtime` | 201 checks through actual plugin code with SDK, HTTP and clock mocks |
| `weather_consumer_fixtures` | Actual weather decoder generates 10 consumer fixture packets |
| `stock_lua_consumer` | 44 scenarios, 321 checks using unchanged upstream .35 functions |
| `packaging` | All 3 existing packaging tests passed |

Runtime regressions include startup DataRef collisions and cleanup; read-only
capabilities surviving Disable; incomplete/reused configuration sequence and
recreated bindings; credential clear and restart latch; occupied/partial/dual
outboxes; failed clear/readback and conservative recovery; malformed raw input;
distinct identical publications and completion ABA; weather expiry, supersession
and busy inbox; metadata/voice ordering; strict ACK/framed-response parsing;
cross-origin echo handling; FIFO; power/generation fences; unrelated completions;
running-worker cancellation and 100 idle wait-entry/shutdown races.

The stock consumer test executes the original INFO dispatch, CPDLC parser,
message stores, uplink display and METAR request gate. It covers session-control
and direct-to-shaped weather, normalization, literal frame-shaped text, NoData,
repeated/sequential reports and inherited timeout/multi-ICAO behavior. Negative
controls confirm that unprotected LOGOFF/direct-to text would cause side
effects. The safe informational envelope prevents those tested effects.

The fixture is external, not redistributed:

```text
/Users/wahltho/dev/Zibo Mod/Original/Zibo Mod Original/B738X_XP12_4_05_35/plugins/xlua/scripts/B738.a_fms/B738.a_fms.lua
SHA-256: ff313b0e88c62845ad1c4a2b1f4bd599f57d8799e8d6707bfc10a3369fd63a8e
```

Enabling this qualification requires the exact source hash. A missing or changed
fixture is a failure, not a silently skipped qualification.

## Independent review closure

Separate agents reviewed runtime integration, configuration, HTTP and weather.
The runtime reviewer did not author that integration. Reported issues were
corrected and covered by regressions before the final test runs:

- Failed reads must not confirm an empty mailbox; failed takeover must retain
  its snapshot without dispatch/replay. Preflight writable fields and rearm only
  at a checked empty boundary. Retire only an unambiguous matching partial
  remainder; never erase an unknown full envelope.
- Preserve pending inbox FIFO, invalidate recreated config bindings, fence
  delivery on power loss and ignore unrelated updater/ACK completions when
  deciding whether weather has competing inbound traffic.
- Synchronize stop flags with the condition-variable mutex to avoid lost
  wakeups; retire malformed raw requests without repeated HTTP attempts.
- Compare file modification timestamps at nanosecond resolution, not just
  seconds. A deterministic test mutates the same inode and size within the
  same mtime second during the actual reader and verifies complete rejection.

Final bounded runtime review reported no remaining P1/P2 blockers. HTTP and
weather reviews reported no remaining findings within their reviewed scope.
The independent configuration reviewer confirmed closure of the timestamp
finding after checking the final implementation and deterministic regression.
These are source reviews and offline test results, not provider acceptance.

The added unload lifecycle scenario initially exposed a stale reference in the
test harness: it simulated Disable after an already completed plugin unload.
The fixture now models a fresh load correctly. Both full final runs above were
repeated after that test-only correction and are clean.

## Reproduce locally

All generated artifacts are outside the iCloud source tree. No `.xpl` is built.
Use the authorized external SDK and original Lua fixture above:

```sh
root="/Users/wahltho/dev/YAL Hoppiehelper/dry-tests"
sdk="/Users/wahltho/Documents/Projects/SDKs/XPlane_SDK"
lua="/Users/wahltho/dev/Zibo Mod/Original/Zibo Mod Original/B738X_XP12_4_05_35/plugins/xlua/scripts/B738.a_fms/B738.a_fms.lua"
cmake -S . -B "$root/cmake" -DYAL_BUILD_PLUGIN=OFF -DYAL_BUILD_TESTS=ON \
  -DYAL_TEST_RUNTIME_WITH_SDK=ON -DYAL_TEST_STOCK_CONSUMER=ON \
  -DXPLANE_SDK_PATH="$sdk" -DYAL_STOCK_LUA_PATH="$lua" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$root/cmake" --parallel 4
ctest --test-dir "$root/cmake" --output-on-failure
cmake -S . -B "$root/asan" -DYAL_BUILD_PLUGIN=OFF -DYAL_BUILD_TESTS=ON \
  -DYAL_TEST_RUNTIME_WITH_SDK=ON -DYAL_TEST_STOCK_CONSUMER=ON \
  -DXPLANE_SDK_PATH="$sdk" -DYAL_STOCK_LUA_PATH="$lua" -DCMAKE_BUILD_TYPE=Debug \
  '-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer' \
  '-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined'
cmake --build "$root/asan" --parallel 4
ctest --test-dir "$root/asan" --output-on-failure
```

Host: AppleClang 21.0.0, arm64 macOS; CMake 4.1.2, Lua 5.4.8 and Python 3.14.10.
The SDK was used for
declarations only in the runtime test; SDK calls are mocked, not a live SDK
runtime. `XPLMPlugin.h` SHA-256:
`6f057c9ad1a0a9832797298b21d11f0b621e0f49336069ca6e7484e8cd9c1d28`.

Final tested source anchors (SHA-256, not release artifact hashes):

```text
cfbda2ea425c10a622389c13b7032ab4cfe621e4e5c0c284e5c43e2c13246b1f  src/YAL_hoppiehelper.cpp
ed968c23900e2e1e9cc46eed2f15bc855bdc955d6a70af603ff278e71bbf668d  src/HoppieConfig.cpp
4d3a46b4e30ec4a78921b71658ed84c45c0d51334f8d630ca2cbfc23514e3615  src/HoppieHttp.cpp
96769b03eca1e00e84ada11e984fdd76f58b44c0670628810f4089563861fc0a  src/SiWeather.cpp
1e1f6b00972aa243225562f52890fca5b9686f2cb2d7fe53c8515c75fbd35d83  tests/test_hoppie_runtime.cpp
7a0e90c8332af8b9669a24ddd8185b10add7deae2a19b6b8439f0657269c0294  CMakeLists.txt
```

Additional syntax checks passed for the macOS and Linux SDK branches using
clang, and the Windows SDK branch plus modules using MinGW GCC 15.2.0.
The HTTP reviewer also cross-linked the Windows adapter test and exercised
the scripted controller under ThreadSanitizer. These are not native Linux or
Windows product/runtime tests. The new GitHub workflow is prepared but has not
run remotely; it needs neither the proprietary SDK nor the external Lua file.

## Qualification still open

- Actual HTTP/DNS/TLS/proxy/cancellation behavior and provider responses;
  native WinHTTP callback and OS handle-lifetime behavior.
- Actual LevelUp consumer and optional public Lua patch qualification.
- Simulator scheduling, FMC storage/timers and audible YAL output. The legacy
  interface cannot reveal hidden Lua resets or guarantee request correlation,
  exact-once speech or successful stock multi-ICAO progression.
- Three-platform product builds and exact source/toolchain/binary provenance,
  package staging, deployment and release qualification.

No live provider request was made. Local and remote X-Plane remain on Hoppie.
No plugin build, deploy, commit, push or release was performed. Existing deploy
artifacts, packaging scripts and manifest contracts are unchanged. The next
gates require separate authorization; the user need not perform manual tests
to complete this approved implementation/review/offline phase.

Related: [design contract](SAYINTENTIONS_IMPLEMENTATION_PLAN.md),
[prior design review](SAYINTENTIONS_REVIEW.md),
[separate YAL handoff](SAYINTENTIONS_YAL_HANDOFF.md).
