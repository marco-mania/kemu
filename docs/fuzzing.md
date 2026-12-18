# Fuzzing

The KEMU agent protocol wire format ([kemu-agent-protocol.md](kemu-agent-protocol.md), sections 4 and 5.3) is implemented once in `agent/common/wireformat.cpp` and shared by KEMU and `kemu-agent`. Because the host parses guest-controlled bytes, this code is fuzzed with [libFuzzer](https://llvm.org/docs/LibFuzzer.html) under AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan). Each target verifies protocol invariants beyond crash safety.

The fuzzers are excluded from regular builds. However, the resulting corpus is included: both the KEMU and agent builds replay every target against its corpus and seeds as standard tests (see [Replay as tests](#replay-as-tests)).

## Targets

| Target        | Input                                                                                              | Verified invariants                                                                                                                                                                                                                                                                                                                                |
| ------------- | -------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `decodebody`  | A single frame body                                                                                | `decodeBody()` accepts only section 4.2-conforming bodies and preserves the exact encoded values (`faithful()` re-reads them via `QCborStreamReader`). Re-encoding an accepted body with `encodeFrame()` decodes to the same bytes. Every `Fields` accessor returns a value exclusively for fields of its type. Rejections always report a reason. |
| `framereader` | Read strategy (mode, scan types, filter, chunk sizes, expiration points) followed by a byte stream | Produces identical frames and end state whether fed at once or in chunks. Scan mode returns only the requested types and frames within the handshake limit, and never fails. All emitted frames conform to section 4.2. A third pass expires partial frames mid-stream.                                                                            |
| `roundtrip`   | A frame type and a procedurally constructed body, including section 4.2 violations                 | `encodeFrame()` emits a valid section 4.1 header. `FrameReader` returns conforming bodies unchanged and rejects all others.                                                                                                                                                                                                                        |

The section 4.2 rules checked by the targets (`conforms()` in `fuzz.h`) are derived independently from the specification rather than reused from the validator under test. `framereader` repeats its input stream up to 64 times so that short inputs trigger the reader's 64 KiB compaction threshold. Input formats are documented at the top of each target's source file.

## Files

All files reside in `agent/fuzz/`:

| File                                                 | Purpose                                                                               |
| ---------------------------------------------------- | ------------------------------------------------------------------------------------- |
| `decodebody.cpp`, `framereader.cpp`, `roundtrip.cpp` | Fuzz targets                                                                          |
| `fuzz.h`                                             | Input reader, `FUZZ_CHECK`, section 4.2 conformance rules, and `roundtrip` operations |
| `makeseeds.cpp`                                      | Seed and dictionary generator                                                         |
| `replay.cpp`                                         | Standalone runner (without libFuzzer) for unit tests and coverage                     |
| `CMakeLists.txt`                                     | Standalone CMake project for the fuzz build                                           |
| `FuzzTargets.cmake`                                  | Target and corpus-test definitions shared by the fuzz build and both test builds      |
| `fuzz.sh`                                            | Convenience wrapper executing all steps below                                         |
| `corpus/<target>/`                                   | Corpus directory per target; one input per file, named by its SHA-1 hash              |
| `corpus/.gitattributes`                              | Marks corpus files as binary so Git preserves raw bytes                               |

## Requirements

- Clang with libFuzzer and sanitizer runtimes. On Ubuntu 24.04: `clang-18` and `libclang-rt-18-dev`; elsewhere, the package providing `libclang_rt.fuzzer` for your Clang version.
- CMake 3.22+ and Ninja.
- Qt 6.5+ (Core module only).
- For coverage reports: `llvm-profdata` and `llvm-cov` matching Clang's LLVM version. If version-suffixed, prepend their directory to `PATH` (on Ubuntu: `/usr/lib/llvm-18/bin`).

## Quick start

Run from the source tree root:

```sh
agent/fuzz/fuzz.sh build                  # Build fuzzers, seeds, and dictionary in build-fuzz/
agent/fuzz/fuzz.sh run framereader 1800   # Fuzz for 30 minutes
agent/fuzz/fuzz.sh merge framereader      # Merge findings into agent/fuzz/corpus/framereader
ctest --test-dir build -R fuzz            # Run corpus replay tests in KEMU's build
```

Override the build directory with `BUILD` and the compiler with `CXX`.

## Step by step

The commands below mirror `fuzz.sh` using `build-fuzz` as the build directory.

### Build

```sh
cmake -S agent/fuzz -B build-fuzz -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-fuzz
```

Targets compile with `-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all`, so every sanitizer violation aborts immediately and libFuzzer saves the triggering input. Qt itself is not instrumented; memory errors inside Qt's CBOR reader surface only if they crash.

### Seeds and dictionary

```sh
build-fuzz/fuzz_makeseeds build-fuzz/seeds
```

Generates deterministic seed artifacts:

- `seeds/decodebody/`: one body per message type containing every specified field, plus section 4.2 edge cases (nesting depths 8 and 9, texts of 4096 and 4097 bytes, half/single floats, integer boundaries, indefinite lengths, tags, `undefined` and other simple values, non-text keys, duplicate keys, invalid UTF-8, trailing bytes).
- `seeds/framereader/`: a full session read at once, in chunks, and repeated past 64 KiB; invalid magic, oversized frame, malformed body; stale bytes before `HELLO`/`WELCOME` in scan mode (section 5.3), filter rejections, and abandoned partial frames.
- `seeds/roundtrip/`: a `HELLO`, nesting depth 9, texts of 4096 and 4097 bytes, and items forbidden by section 4.2.
- `seeds/agent.dict`: protocol magic, message types, length limits, CBOR heads relevant to section 4.2, and all field names and text values above encoded as CBOR text.

Seeds and the dictionary are generated rather than committed; only the corpus is version-controlled. The replay tests also generate seeds because seeds capture exact boundary cases, whereas corpus merging retains only inputs that increase coverage.

### Fuzzing

```sh
mkdir -p build-fuzz/work/framereader build-fuzz/artifacts
build-fuzz/fuzz_framereader -dict=build-fuzz/seeds/agent.dict -max_len=8192 \
    -max_total_time=1800 -print_final_stats=1 \
    -artifact_prefix=build-fuzz/artifacts/framereader- \
    build-fuzz/work/framereader agent/fuzz/corpus/framereader build-fuzz/seeds/framereader
```

- New inputs are written to the first directory (`work/<target>`); the committed corpus and seeds are read-only.
- `-max_len` is `8192` for `decodebody` and `framereader` (room for a 4097-byte text plus several frames) and `4096` for `roundtrip`.
- Omit `-dict` for `roundtrip`, as its input format is not CBOR.
- To utilize multiple cores, run targets in parallel or pass `-fork=N`.

In the campaign logged below, single-core throughput reached roughly 1,600 exec/s for `framereader`, 9,800 exec/s for `roundtrip`, and 55,000 exec/s for `decodebody`.

### Findings

libFuzzer stops on the first finding and writes it to `build-fuzz/artifacts/<target>-crash-<sha1>` (or `-leak-`, `-timeout-`, `-oom-`). Handle it as follows:

1. **Reproduce:** `build-fuzz/fuzz_<target> build-fuzz/artifacts/<target>-crash-<sha1>`
2. **Minimize:** `build-fuzz/fuzz_<target> -minimize_crash=1 -runs=100000 build-fuzz/artifacts/<target>-crash-<sha1>` writes progressively smaller `minimized-from-…` files to the working directory; the last one is smallest. (No files are written if the input is already minimal.)
3. **Fix:** Add the minimized bytes as a unit test in `agent/autotests/agentwireformattest.cpp` and fix the bug.
4. **Preserve:** Copy the minimized input to `agent/fuzz/corpus/<target>/`, named by its SHA-1 (`sha1sum`), so future corpus tests cover it.

Target-check failures (`check failed:` on stderr) follow the same workflow unless the target invariant itself is buggy—in that case, fix the target and note it in the commit message.

### Adding to the corpus

```sh
build-fuzz/fuzz_framereader -merge=1 -max_len=8192 agent/fuzz/corpus/framereader \
    build-fuzz/work/framereader build-fuzz/seeds/framereader
```

`fuzz.sh merge` runs this command. Using the committed corpus as the destination adds only inputs that provide new coverage and removes nothing. After changes to `wireformat.cpp`, it usually adds inputs even if the run reported nothing new: libFuzzer measures coverage on the changed code and, while loading, saves inputs that cover it differently to the work directory. Because files are SHA-1-named, concurrent additions merge in Git without conflicts. Commit any new files alongside a new entry in the [Log](#log).

### Minimizing the corpus

```sh
mkdir -p build-fuzz/merged/framereader
build-fuzz/fuzz_framereader -merge=1 -max_len=8192 build-fuzz/merged/framereader \
    agent/fuzz/corpus/framereader build-fuzz/work/framereader build-fuzz/seeds/framereader
rm -rf agent/fuzz/corpus/framereader
mv build-fuzz/merged/framereader agent/fuzz/corpus/framereader
```

`fuzz.sh minimize` rebuilds the corpus as the smallest set covering the union of the existing corpus, work directory, and seeds. Because different Clang versions measure coverage slightly differently and minimization replaces files even without new findings, run it only after substantial changes to `wireformat.cpp` and commit it separately.

### Replay as tests

`FuzzTargets.cmake` registers one replay test per target in both KEMU's build (`fuzzdecodebodytest`, `fuzzframereadertest`, `fuzzroundtriptest`) and the agent's build (`agentfuzz…test`). Each test runs its target once over every corpus and seed file via `replay.cpp` (using that build's compiler and flags) and fails on any invariant violation. The prerequisite test `fuzzseedstest` (`agentfuzzseedstest`) generates the seeds first; CTest enforces this dependency even when running a single target test:

```sh
ctest --test-dir build -R fuzz --output-on-failure
build/bin/fuzzframereadertest path/to/input   # Run against a single input
```

### Coverage

```sh
cmake -S agent/fuzz -B build-fuzz/coverage -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DKEMU_FUZZ_COVERAGE=ON
cmake --build build-fuzz/coverage
LLVM_PROFILE_FILE=build-fuzz/coverage/framereader.profraw \
    build-fuzz/coverage/fuzz_framereader agent/fuzz/corpus/framereader
# … repeat for decodebody and roundtrip
llvm-profdata merge -o build-fuzz/coverage/all.profdata build-fuzz/coverage/*.profraw
llvm-cov report -instr-profile=build-fuzz/coverage/all.profdata build-fuzz/coverage/fuzz_decodebody \
    -object build-fuzz/coverage/fuzz_framereader -object build-fuzz/coverage/fuzz_roundtrip \
    agent/common/wireformat.cpp
```

`fuzz.sh coverage` also outputs annotated HTML to `build-fuzz/coverage/html/`. Uncovered lines indicate missing edge cases in the seeds.

## When to fuzz

Fuzz on events, not on a schedule. Between runs, `ctest` replay tests guard the existing corpus.

- **Changes to `agent/common/wireformat.cpp` or a fuzz target:** Fuzz affected targets (default: 30 min each).
- **Qt minor upgrades:** Fuzz all three targets. Behavior changes in Qt's CBOR reader (see the `int64` log entry) are only caught by replay tests if an existing input triggers them.
- **Major changes (e.g., new protocol versions):** Add seeds and unit tests first, then fuzz each target for 1–2 hours.

**When to stop:** A target is saturated when no `NEW` lines appear and `cov:` stagnates for 10–15 minutes. Longer runs yield negligible value. For `wireformat.cpp`, saturation is typically reached within 30 minutes.

**After fuzzing:** Merge new inputs into the corpus and log the run below. Only minimize the corpus after major changes, in a separate commit.

## Log

### 2026-12-17

Clang 18.1.3 on Ubuntu 24.04, one core per target. Qt 6.4.2 (with the fuzz build's minimum Qt version temporarily lowered locally).

| Target        | Code               | Time   | Inputs run   | Corpus    | Findings |
| ------------- | ------------------ | ------ | ------------ | --------- | -------- |
| `decodebody`  | before `int64` fix | 15 min | 52 million   | —         | none     |
| `framereader` | before `int64` fix | 15 min | 1.0 million  | —         | none     |
| `decodebody`  | with `int64` fix   | 30 min | 98.8 million | 448 files | none     |
| `framereader` | with `int64` fix   | 30 min | 2.9 million  | 410 files | none     |
| `roundtrip`   | with `int64` fix   | 30 min | 17.7 million | 381 files | none     |

The value-preservation check in `decodebody` was added after the first two runs. On the seeds, it revealed that `QCborValue` decodes $-2^{64}$ as `0` and unsigned integers above $2^{63} - 1$ as doubles, which `Fields` treated as missing. Fixed in _wire format: refuse integers outside the int64 range_; section 4.2 now restricts integers to the signed 64-bit range.

Across all three corpora, coverage reaches **84% of lines** and **93% of functions** in `wireformat.cpp`. Uncovered paths: `messageName()` and `FrameReader::stopScan()` (not invoked by the targets), a fallback for reader states that Qt already reports earlier as errors, and the rejection path for a body that passes the validator but fails `QCborValue` decoding (which would indicate a mismatch between the two).

### 2026-12-17, second run

Clang 23.1.7 on Arch Linux, Qt 6.12.1, one core.

| Target        | Code      | Time   | Inputs run  | Corpus          | Findings |
| ------------- | --------- | ------ | ----------- | --------------- | -------- |
| `framereader` | `b430a2d` | 30 min | 1.9 million | 427 files (+17) | none     |

### 2026-12-18, after the repeated-key fix

Clang 18.1.3 on Ubuntu 24.04, one core per target. Qt 6.4.2 (with the fuzz build's minimum Qt version temporarily lowered locally).

| Target        | Code       | Time   | Inputs run   | Corpus     | Findings |
| ------------- | -----------| ------ | ------------ | ---------- | -------- |
| `decodebody`  | `7b3635fd` | 15 min | 31.1 million | +115 files | none     |
| `framereader` | `7b3635fd` | 15 min | 1.2 million  | +25 files  | none     |
| `roundtrip`   | `7b3635fd` | 15 min | 6.0 million  | +22 files  | none     |

All targets saturated: no `NEW` lines, no `cov:` growth. The merge still added inputs covering the changed code.
