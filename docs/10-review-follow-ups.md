# Lattice: review follow-ups (plans M0–M7, charter, and a light pass over the code)

## Status
| Item | State | As built |
|------|-------|----------|
| A1 | Done | `linux-asan` preset, `linux-test --asan`, a CI job. First-run findings: the LV2 SDK's and JUCE's JSON reader's own (`scripts/ubsan-ignorelist.txt`), and a negative double cast to unsigned in a test |
| A2 | Done | `tests/fuzz/ParserFuzzTests.cpp`, short in every run and long in `[slow]`. Found and fixed: a parameter saved as "nan" crashed the Synth; any mixer value saved as "nan" reached the output; infinite frequencies in tunings. A loaded set is now put right (`src/core/model/SetRepair.h`) |
| A3 | Done | Proven by a manual run. Scheduled runs start from `main`'s workflow, so they do this once M6 is merged; until then `gh workflow run ci.yml --ref <branch> -f nightly=true` |
| A4 | Done | `src/platform/CrashHandler.h`: a report in `<userdata>/logs` names the plugin running, the module and the stack, with a minidump on Windows |
| B1 | Done; a quiet-machine figure to confirm | `PluginHost` has the one tick. `--idle 20`, machine in use: no plugins 0.20% → 0.16%, 8 plugins 0.33% → 0.13% (budget 0.30%). Quiet machine, 2027-01-01, median of 3: no plugins **0.22%** (pass), 8 plugins **0.31%** (over by 0.01; runs 0.25–0.36%). The thread behind it was JUCE's timer thread, kept busy by a mouse poll ten times a second that every text field switches on. JUCE is patched (`cmake/patches/juce-mouse-poll-1.cmake`): in an ordinary session, `--idle 45`, median of 3, no plugins **0.12%** (0.10–0.17%), 8 plugins **0.18%** (0.17–0.20%). The mixer strips' own polling (since 6d) went too, with no measurable gain. Confirm in the next quiet session |
| B2 | Done | `HostedPluginDevice`, "Rest". 30 idle test synths at 64 samples: 5.6% → 0.06% of a core. VST3 and LV2 have no way to say they sleep, so they rest after ten seconds of silence, and instruments only with the transport stopped |
| B3 | Done | Looping stays "no" in the play head: clips loop, the transport doesn't |
| B4, B5 | In 6g | |
| C1 | Done | `tests/data/sets/`, saved by the old milestones' own builds; tags `m0`–`m5` |
| C2 | Done | "Put off", below: the "Proposed" column awaits your say |
| C3 | Before 6f | |
| D | Done | |

## Context
You asked for a review of the plans and a light review of the code, with a plan for whatever is worth going back to. I read the index, the preliminary plan, M6, M7, the charter, the reference-machine log, and the "Not done" and "Deviation" notes in M2–M5. In the code I read the build and CI files, `RtShared`, `WorkerPool`, and the 6a–6c hosting code (`PluginDevice`, `PluginHost`, `PluginTuning`, the CLAP process path), and grepped the rest for patterns. I did not build or run anything, so every code finding below is from reading, and each one starts with a step that confirms it.

The overall state is good: the plans are consistent with each other, the as-built notes are honest about deviations, and the real-time code I read follows the charter. What I found falls into four groups: gaps in the safety net, places where 6a–6c drifted from the charter, things M7 needs that are cheaper to start now, and plan upkeep.

**When implementing:** work on a branch from `m6-plugins-external` (or after 6c's hands-on check, whichever comes first).

## When to do each part
| Part | When | Why then |
|------|------|----------|
| A. Safety net | Now, before 6d | Cheap, and 6d–6f add the riskiest code yet (MIDI out threads, IPC, shared memory) |
| B. Hosting vs the charter | B1–B3 now; B4–B5 in 6g | B1–B3 are small and touch code that is fresh; B4–B5 need 6g's measurements |
| C. Started early for M7 | C1–C2 now; C3 before 6f | Each gets more expensive the longer it waits |
| D. Plan upkeep | Now, one commit | Docs only |

## A. Safety net

### A1. An AddressSanitizer + UBSan run on Linux
- **Gap:** the presets cover RTSan and TSan (`CMakePresets.json`, `scripts/linux-test.sh:36-41`), but nothing catches out-of-bounds reads, use-after-free, or undefined behaviour. The code now has a hand-written CLAP host (`src/hosting/clap/ClapInstance.cpp`, 1,204 lines of C-API pointers), five file parsers, and raw-pointer hand-offs between `PluginHost` and devices (`PluginHost.cpp:159-176`).
- **Do:**
  - Add `LATTICE_ASAN` to `CMakeLists.txt` beside `LATTICE_TSAN` (`-fsanitize=address,undefined -fno-sanitize-recover=undefined`), a `linux-asan` preset, and `--asan` in `linux-test.sh`.
  - Leave `lattice_alloc_hooks` out of that build, as `tests/CMakeLists.txt:86` already does for TSan.
  - Add `--asan` to the Linux matrix in `.github/workflows/ci.yml:48`.
- **Expect** some first-run findings; fix or note each.

### A2. Fuzz the parsers of files the user can be handed
- **Gap:** the only fuzzing is undo and pad input. `ScalaParser`, `TunParser`, `ColundiTextParser`, `MidiImport`, `SurfaceDefinition` (JSON), `ScanProtocol`, and `LiveSet::loadFromXml` all read files from outside.
- **Do:** one Catch2 test per parser, in the style of `tests/ui/UndoFuzzTests.cpp`: start from the valid fixtures in `tests/data/`, apply seeded random byte edits and truncations, and require "a result or an error, never a crash or a hang". Tag the long version `[slow]`; run it under A1's build nightly.

### A3. The nightly gates run where the work is
- **Gap:** GitHub runs `schedule` only on the default branch. So the nightly `[slow]`/`[stress]` tests and the callgrind comparison (`ci.yml:38-40, 65-66`) only ever test `main`, which stands still for the length of a milestone. M5's notes say "Callgrind wasn't run for 5g".
- **Do:** in the scheduled run, check out the most recently pushed `m*` branch (a first step that resolves the ref, then `actions/checkout` with it), falling back to `main`.

### A4. A crash dump for the app itself — moved up from M7
- **Gap:** only the scanner has a crash handler (`src/hosting/scan/ScannerMain.cpp`). Since 6b, third-party plugins run inside the app, so a crash is now likely to be a plugin's, and nothing records which.
- **Do:** a small `platform::installCrashHandler` (`src/platform/`): a minidump on Windows (`MiniDumpWriteDump` from the unhandled-exception filter), and on Linux the scanner's `write()`-only signal handler extended with a backtrace. Dumps go to `<userdata>/logs/`, never uploaded. Record the plugin being called on each audio thread (`rt::ScopedForeignCode` in `PluginDevice.cpp:375` is the place) so the dump names it.
- M7's installer item then only has to ship it.

## B. Where 6a–6c drifted from the charter

### B1. Three 30 Hz timers that never calm down
- **Found:** `PluginTuning` starts a 30 Hz timer in its constructor and never stops it (`PluginTuning.cpp:26`), allocating two vectors a tick once plugins exist. `PluginHost` ticks at 30 Hz while any plugin is live (`PluginHost.cpp:345, 374`). Every CLAP instance has its own 30 Hz timer (`ClapInstance.cpp:441`).
- **Why it matters:** the charter's rule is "no refreshing when nothing changes", and M4 spent two quiet-machine sessions getting idle to 0.19–0.24% against a 0.3% budget.
- **Do:**
  1. Measure first: `lattice_ui_bench --idle` with no plugins, and with a few test CLAPs loaded.
  2. `PluginTuning`: run only while a plugin instrument is live or the master is waiting to retry; otherwise update on what changes a tuning (a snapshot publish, a tuning edit, a plugin going live).
  3. `PluginHost` and CLAP: one shared tick, calm when no report flag, restart request, or pending capture is set (the `anyReport` atomics already say so), as `SessionController.cpp:120` does.

### B2. Sleeping plugins still cost a full process call
- **Found:** `ClapPluginInstance::processBlock` reads the plugin's status only for `CLAP_PROCESS_ERROR` (`ClapInstance.cpp:983-986`). `HostedPluginDevice::process` calls the plugin every block whatever it holds (`PluginDevice.cpp:377`).
- **Why it matters:** the charter asks that silent devices skip work. A set with 30 plugin tracks, most of them idle, pays for all 30.
- **Do:** when a CLAP returns `CLAP_PROCESS_SLEEP` (or `TAIL` and its tail has run out) and the block has no events and silent input, skip the call and clear the output, waking on the next event or non-silent input. For VST3, the same with JUCE's tail length. Test with the test CLAP (give it a sleep status) that output is identical with and without the skip; add a bench case of 30 sleeping plugins.

### B3. Small leaks and a race in `PluginHost` / `PluginDevice`
- `PluginHost::describe` appends a new `PluginSpecDevice` to `specs` on every pages or revision change and never frees one (`PluginHost.cpp:528`). `described`, `revisions`, and `failures` keep entries for devices that are gone. This is the "memory not explained by content" the M7 soak fails on. **Do:** drop a device's entries in its `onGoing`, and replace the cached spec in place of appending (hold it by `shared_ptr` if a caller may still hold the old one).
- `HostedPluginDevice::getPosition` reads `blockTime`, which the audio thread writes each block (`PluginDevice.cpp:313, 407`). Plugins also ask for the position from their UI thread. **Do:** publish it through the existing `Seqlock` (`src/core/Seqlock.h`). While there, fill in looping and recording, which plugins that sync to the host read.

### B4. Set loading with plugins: serial, on the message thread (6g)
- **Found:** `PluginHost::loadNext` makes one instance per 30 Hz tick, on the message thread (`PluginHost.cpp:250-289`). The charter's Loading table says "plugin instances load in parallel", and M6's starting point planned a `PluginInstancePool`.
- **What is and isn't fixable:** VST3 and CLAP both require creation on the main thread, so true parallel loading in-process isn't available. But the 33 ms wait between plugins is ours: 30 light plugins cost a second of pure waiting.
- **Do:** load in a time-boxed loop (keep going until about 8 ms of the turn is used, then yield), show progress in the status bar, and time it in `startup.log`. Restate the charter line as what's achievable ("never blocks the window for more than a frame per plugin the plugin itself doesn't cause"), and note that 6f's sandbox processes are where plugins can load in parallel.

### B5. Add plugins to the idle and load measurements (6g)
- 6g already adds plugins to the reference set and the soak. Add two lines: idle CPU with plugins loaded (B1's number, kept as a baseline), and reference-set load time with its six plugins against the 3 s target.

## C. Things M7 needs that are cheaper to start now

### C1. Saved sets from each format version
- **Found:** M7's "set format check" needs "test sets saved by every milestone build". The format is at version 3 (`LiveSet.h:190`), the repo holds no `.lset` file, and there are no git tags.
- **Do:**
  - Tag the milestone merge commits (`m0` … `m5`) so old builds can be found.
  - Save a set with the current build that uses every feature (groups, racks, a Drum Rack, sidechain, mappings, a plugin) to `tests/data/sets/v3-m6.lset`. For versions 1 and 2, build the tagged commits once and save one each (or write them by hand from the format's history if a build no longer works).
  - A test loads each one and checks it against the expected tree. From here on, each phase that changes the format adds a file.

### C2. One place for everything that's been put off
- **Found:** deferred items sit in six documents. Collected, they are:
  - **M2:** the Repeat launch mode.
  - **M3:** a rack switched off isn't latency-aligned; a sidechain takes the source's uncompensated output; Linux rtkit and the "no real-time priority" warning; macOS audio workgroups.
  - **M4:** "follow the playing clips"; zoom commands; grouping devices into a rack (Ctrl+G); the disk meter.
  - **M5:** the main window's changes made during the feed's tick show a refresh late; Push 3 MPE; the hands-on checks of 5e and 5f, which wait for hardware.
  - **M6:** multi-out routing; MIDI and MPE facts for VST3/LV2 unknown until first load; the scan time limit has no setting; plugin allocations uncounted on Windows.
  - **Charter, never assigned a milestone:** "lock audio memory" (`VirtualLock`/`mlock`); pinning workers to cores; AVX-512 kernels; the input-latency debug panel.
  - **Reference machine:** LatencyMon never ran; latencies are as drivers report them, with no loopback measurement.
- **Do:** a table in `docs/10-review-follow-ups.md` with each item, where it came from, and one of: a milestone, "post-MVP", or "dropped, because…". The M7 acceptance run then has a list to check instead of six documents to reread. I'd propose dropping AVX-512 (the reference machine can't measure it) and worker pinning unless 6g's numbers ask for it; the rest is your call when we go through the table.

### C3. Linux real-time priority before the sandbox depends on it
- **Found:** M3 left rtkit and the warning undone, so Linux workers silently run at normal priority when `startRealtimeThread` is refused (`WorkerPool.cpp:91-92`). The audio thread then spins without bound waiting for a pre-empted worker (`WorkerPool.cpp:201`). 6f's helper process plans to use the same mechanism.
- **Do before 6f:** `platform::requestRealtime` with the rtkit path, a status the Audio tab shows ("workers are not real-time: how to fix"), and, when priority is refused, fall back to fewer workers.

## Put off
Everything earlier plans put off, in one list (C2). M7's acceptance run checks it. "Proposed" is open until you've been through it.

| Item | From | Proposed |
|------|------|----------|
| Linux real-time priority through rtkit, and the "no real-time priority" warning | M3 | M6, before 6f (C3) |
| MIDI and MPE facts of VST3 and LV2 plugins, unknown until first load | M6 (6a) | M6, 6g |
| A setting for the scan's time limit | M6 (6a) | M6, 6g |
| A rack switched off isn't latency-aligned | M3 | M7 |
| A sidechain takes its source's uncompensated output | M3 | M7 |
| The main window's changes made during the feed's tick show a refresh late | M5 | M7 |
| Grouping devices into a rack (Ctrl+G) | M4 | M7 |
| Zoom commands | M4 | M7 |
| "Lock audio memory" (`VirtualLock`/`mlock`) | Charter | M7, if the soak test shows page faults |
| LatencyMon on the reference machine | Charter | M7's sign-off (it needs you at the machine) |
| Loopback latency measurement | Charter | When there's an audio interface |
| Push 3 MPE; the hands-on checks of 5e and 5f | M5 | When the hardware is here |
| The Repeat launch mode | M2 | Post-MVP (already in M7's list) |
| "Follow the playing clips" | M4 | Post-MVP |
| The disk meter | M4 | Post-MVP: nothing streams from disk until audio tracks |
| The input-latency debug panel | Charter | Done in effect: Preferences' Audio tab shows the probe's figures |
| Multi-out routing for plugins | M6 (6b) | Post-MVP |
| macOS audio workgroups | M3 | With the macOS port |
| Plugins' allocations counted on Windows | M6 (6b) | Dropped: a Windows plugin allocates with its own allocator, out of sight; Linux counts them |
| AVX-512 kernels | Charter | Dropped: the reference machine can't measure them |
| Workers pinned to cores | Charter | Dropped, unless 6g's numbers ask for it |

## D. Plan upkeep (one docs commit)
- `docs/README.md`: the charter is listed as "Draft" though it has been enforced since M0; mark it "In force". M7 stays Draft.
- `09-performance-charter.md` §5 says SIMD is chosen "through xsimd dispatch" with AVX-512 versions. As built it's Lattice's own dispatch over SSE2 and AVX2 (`devices/dsp/Simd.h`). Say so. §7's M6 line "total latency measured with the audio interface" needs "when one exists".
- `00-preliminary-plan.md` "Key risks": the MTS-ESP license (0BSD), its Linux library, and CLAP hosting are all settled; move them to a "Resolved" line with the date. Same for M7's licensing list.
- `07-m6-plugins-external.md` "Tests" 1 lists ten test plugins; record which exist (the JUCE synth, the test CLAP pair, the crash and hang files) and which behaviours live inside the test CLAP instead of being plugins of their own.
- A `CLAUDE.md` in `lattice-app/` with the build and test commands and the two build traps we've hit (MSVC LTCG corruption: build in a fresh folder first; restored files keep old timestamps). They live only in my memory files today.

## Looked at and left alone
- `RtShared` (`src/core/RtShared.h`): correct as written; the reader count and pointer share a cache line, but there are only two read scopes per block (`AudioEngine.cpp:277-278`), so there's nothing to gain.
- `WorkerPool`'s ticket scheme: reads correctly and is tested for bit-identical output.
- The mutexes in `src/engine/AudioEngine.cpp`: all on MIDI and message threads, as their comments say.
- The 33 OS `#if`s outside `src/platform/` are nearly all in hosting (CLAP windows, library loading), where the plugin APIs differ by OS; moving them wouldn't make anything clearer.
- File sizes (`MainShell.cpp` at 1,710 lines is the largest): no change proposed.

## Verification
- **A1–A3:** `scripts/linux-test.ps1 --asan` passes locally; CI shows the new job green; a manually dispatched scheduled-style run checks out the milestone branch.
- **A2:** the fuzz tests pass on Windows and under ASan on Linux.
- **A4:** the forced-crash path (a hidden test command that dereferences null inside a test plugin's process call) leaves a dump in `<userdata>/logs/` naming the plugin.
- **B1:** `lattice_ui_bench --idle 60` before and after, no plugins and with plugins; the "above a bare window" figure with no plugins is no higher than M5's 0.25–0.27%. Final numbers on a quiet machine — I'll ask before arranging that session.
- **B2:** new hosting tests (identical output with the skip; wakes on a note); the new bench case.
- **B3:** a test that changes pages 1,000 times and removes the device, then checks the host's maps and spec list are back to their starting sizes; TSan run clean on the play-head read.
- **B4:** load time of a set with 30 test CLAPs before and after, from `startup.log`.
- **C1:** the fixture test passes on both OSes. **C3:** in Docker (no real-time rights) the status reads "not real-time" and the worker count drops.
- **Throughout:** the fast tests on Windows (`ctest -j 8`) and the default Docker run with warnings as errors, as every phase ends.
