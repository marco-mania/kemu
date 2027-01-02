# Fuzzing

Three parts of KEMU parse bytes it cannot trust, two from guests and one from downloaded files, and all are fuzzed with [libFuzzer](https://llvm.org/docs/LibFuzzer.html) under AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan):

- The KEMU agent protocol wire format ([kemu-agent-protocol.md](kemu-agent-protocol.md), sections 4 and 5.3), implemented once in `agent/common/wireformat.cpp` and shared by KEMU and `kemu-agent`.
- The services of KEMU's virtual networks in `src/utils/`: the gateway responder and the DHCP and DNS servers, which answer guest frames inside the KEMU process.
- The OVF parser in `src/utils/ovfparser.cpp`, which reads the descriptor and manifest of OVA files from wherever users get them.

Each target verifies invariants beyond crash safety. The fuzzers are excluded from regular builds. However, the resulting corpus is included: KEMU's build replays every target against its corpus and seeds as standard tests, and the agent's build does so for the wire format (see [Replay as tests](#replay-as-tests)).

## Targets

| Target        | Fuzzed code                                                                     | Input                                                                                                                                                                                                                                          | Verified invariants                                                                                                                                                                                                                                                                                                                                |
| ------------- | ------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `decodebody`  | `decodeBody()` in `wireformat.cpp`                                              | A single frame body                                                                                                                                                                                                                            | `decodeBody()` accepts only section 4.2-conforming bodies and preserves the exact encoded values (`faithful()` re-reads them via `QCborStreamReader`). Re-encoding an accepted body with `encodeFrame()` decodes to the same bytes. Every `Fields` accessor returns a value exclusively for fields of its type. Rejections always report a reason. |
| `framereader` | `FrameReader` in `wireformat.cpp`                                               | Read strategy (mode, scan types, filter, chunk sizes, expiration points) followed by a byte stream                                                                                                                                             | Produces identical frames and end state whether fed at once or in chunks. Scan mode returns only the requested types and frames within the handshake limit, and never fails. All emitted frames conform to section 4.2. A third pass expires partial frames mid-stream.                                                                            |
| `roundtrip`   | `encodeFrame()` and `FrameReader` in `wireformat.cpp`                           | A frame type and a procedurally constructed body, including section 4.2 violations                                                                                                                                                             | `encodeFrame()` emits a valid section 4.1 header. `FrameReader` returns conforming bodies unchanged and rejects all others.                                                                                                                                                                                                                        |
| `netstack`    | `dhcpserver.cpp`, `dnsserver.cpp`, `gatewayresponder.cpp`, and `ipv4frames.cpp` | A setup byte (a pool of 1 to 8 addresses, optionally no DHCP server), then records of a guest index, a frame length (16 bits, little-endian), and the frame. The target writes the guest's MAC into each frame, as the switch passes no other. | Every frame a service sends comes from its own MAC, goes to the frame's sender or to everyone, and is ARP or IPv4 with UDP or ICMP with consistent lengths, valid checksums, and no fragments. One guest frame makes the services send at most 8 frames. No address is leased to two guests or outside the pool.                                   |
| `ovfparse`    | `ovfparser.cpp`                                                                 | An OVF descriptor, also read as a manifest; its first bytes also give a quantity and units for `quantityToBytes()`                                                                                                                             | Parsed descriptors have a virtual system, simplified name, trimmed annotation, distinct licenses, no negative sizes, MACs as `aa:bb:cc:dd:ee:ff`, and blank disks without compression. Manifest digests are lower-case hex of the right length. `quantityToBytes()` is linear in the quantity and exact for `byte * base^exponent`, 0 on overflow. |

The section 4.2 rules checked by the wire-format targets (`conforms()` in `fuzz.h`) are derived independently from the specification rather than reused from the validator under test. `framereader` repeats its input stream up to 64 times so that short inputs trigger the reader's 64 KiB compaction threshold. `netstack` connects the three services as `VirtualSwitch` does on a network with DHCP and a local DNS zone, and feeds them the frames of four guests; the DNS server does not forward, so a run sends nothing to the host's resolver. `ovfparse` reads its input from a `QBuffer`, as the OVA import does; its units check leaves out the bases 0 and 1, where `0^0` and `1^65` are a matter of policy. Input formats are documented at the top of each target's source file; `fuzz/fuzz.sh list` lists the targets.

## Projects and files

Fuzz targets live next to the code they fuzz, in the tree that builds it. Each group is a standalone CMake project, a _project_ for `fuzz.sh`:

- **`wireformat`** in `agent/fuzz/`: the wire format belongs to `kemu-agent`'s tree, which builds and replays its corpora without KEMU's other sources.
- **`network`** in `fuzz/network/`: the network services are KEMU's.
- **`ovf`** in `fuzz/ovf/`: the OVF parser is KEMU's too; its seeds are the parser's test data.

What all targets share is in `fuzz/`: the script and the log.

| File                                                            | Purpose                                                                                  |
| --------------------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| `fuzz/fuzz.sh`                                                  | Convenience wrapper executing all steps below, for every target                          |
| `fuzz/LOG.md`                                                   | Log of fuzzing runs: toolchain, duration, inputs, findings                               |
| `agent/fuzz/decodebody.cpp`, `framereader.cpp`, `roundtrip.cpp` | Wire-format targets                                                                      |
| `agent/fuzz/fuzz.h`                                             | Section 4.2 conformance rules and `roundtrip` operations                                 |
| `agent/fuzz/fuzzinput.h`                                        | Entry point, `FUZZ_CHECK`, and input reader, for all projects                            |
| `agent/fuzz/replay.cpp`                                         | Standalone runner (without libFuzzer) for unit tests and coverage, for all projects      |
| `fuzz/network/netstack.cpp`                                     | Network target                                                                           |
| `fuzz/network/netfuzz.h`                                        | The network of the target and its seeds                                                  |
| `fuzz/ovf/ovfparse.cpp`                                         | OVF target                                                                               |
| `makeseeds.cpp`                                                 | Seed and dictionary generator, one per project                                           |
| `CMakeLists.txt`                                                | Standalone CMake project for the fuzz build, one per project                             |
| `FuzzTargets.cmake`                                             | Target and corpus-test definitions shared by a project's fuzz build and the test builds  |
| `corpus/<target>/`                                              | Corpus directory per target, in its project; one input per file, named by its SHA-1 hash |
| `corpus/.gitattributes`                                         | Marks corpus files as binary so Git preserves raw bytes                                  |

## Requirements

- Clang with libFuzzer and sanitizer runtimes. On Ubuntu 24.04: `clang-18` and `libclang-rt-18-dev`; elsewhere, the package providing `libclang_rt.fuzzer` for your Clang version.
- CMake 3.22+ and Ninja.
- Qt 6.5+: Core for `wireformat` and `ovf`, Core and Network for `network`.
- For coverage reports: `llvm-profdata` and `llvm-cov` matching Clang's LLVM version. If version-suffixed, prepend their directory to `PATH` (on Ubuntu: `/usr/lib/llvm-18/bin`).

## Quick start

Run from the source tree root:

```sh
fuzz/fuzz.sh list                   # Targets, their projects, and the code they fuzz
fuzz/fuzz.sh build                  # Build fuzzers, seeds, and dictionaries in build-fuzz/<project>/
fuzz/fuzz.sh run framereader 1800   # Fuzz for 30 minutes
fuzz/fuzz.sh merge framereader      # Merge findings into agent/fuzz/corpus/framereader
ctest --test-dir build -R fuzz      # Run corpus replay tests in KEMU's build
```

`build`, `replay`, and `coverage` take target names to restrict them; without, they cover all targets. Override the build directory with `BUILD` and the compiler with `CXX`.

## Step by step

The commands below mirror `fuzz.sh` for `framereader`, using `build-fuzz` as the build directory. For another target, use its project's directory (`agent/fuzz`, `fuzz/network`, or `fuzz/ovf`) and build directory (`build-fuzz/wireformat`, `build-fuzz/network`, or `build-fuzz/ovf`).

### Build

```sh
cmake -S agent/fuzz -B build-fuzz/wireformat -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-fuzz/wireformat
```

Targets compile with `-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all`, so every sanitizer violation aborts immediately and libFuzzer saves the triggering input. With `-fsanitize-address-use-after-return=always`, ASan also catches references into stack frames that have returned, such as a `QStringBuilder` kept beyond its operands, at little cost. `fuzz_makeseeds` is sanitized the same way, without libFuzzer. All projects set the Qt definitions that `KDECompilerSettings` sets for KEMU and `kemu-agent`, among them `QT_USE_QSTRINGBUILDER`, so the fuzzed code compiles as it ships. Qt itself is not instrumented; memory errors inside Qt (its CBOR and XML readers) surface only if they crash. KEMU's sources in `network` log to a category that KEMU's build declares with ECM; the fuzz build declares it itself.

### Seeds and dictionary

```sh
build-fuzz/wireformat/fuzz_makeseeds build-fuzz/wireformat/seeds
```

Generates deterministic seed artifacts:

- `seeds/decodebody/`: one body per message type containing every specified field, plus section 4.2 edge cases (nesting depths 8 and 9, texts of 4096 and 4097 bytes, half/single floats, integer boundaries, indefinite lengths, tags, `undefined` and other simple values, non-text keys, duplicate keys, invalid UTF-8, trailing bytes).
- `seeds/framereader/`: a full session read at once, in chunks, and repeated past 64 KiB; invalid magic, oversized frame, malformed body; stale bytes before `HELLO`/`WELCOME` in scan mode (section 5.3), filter rejections, and abandoned partial frames.
- `seeds/roundtrip/`: a `HELLO`, nesting depth 9, texts of 4096 and 4097 bytes, and items forbidden by section 4.2.
- `seeds/agent.dict`: protocol magic, message types, length limits, CBOR heads relevant to section 4.2, and all field names and text values above encoded as CBOR text.

In `build-fuzz/network`, the generator writes:

- `seeds/netstack/`: DHCP leases, renewals, releases, declines, and a pool too small for two guests; name and reverse lookups between the guests, names outside the zone, EDNS, and malformed questions; ARP, ping with and without IP options, and frames the services must ignore (too short, IPv6, VLAN-tagged, fragments, other ports). They are built with the frame helpers of the unit tests in `autotests/netframes.h`.
- `seeds/net.dict`: EtherTypes, ports, the DHCP magic cookie, the network's addresses and MACs, and the DNS names of the zone and the guests.

In `build-fuzz/ovf`, the generator writes:

- `seeds/ovfparse/`: the descriptors and manifests of `autotests/data/`, the parser's test data: exports of several hypervisors, OVF 0.9 and 2.0, a collection, EULAs, vendor extensions, entity expansion, overflowing sizes, and broken documents.
- `seeds/ovf.dict`: the namespaces, elements, attributes, resource types, disk references, units, and manifest prefixes the parser looks for.

Seeds and dictionaries are generated rather than committed; only the corpus is version-controlled, and for `ovf` the test data the seeds are copied from. The replay tests also generate seeds because seeds capture exact boundary cases, whereas corpus merging retains only inputs that increase coverage.

### Fuzzing

```sh
mkdir -p build-fuzz/wireformat/work/framereader build-fuzz/wireformat/artifacts
build-fuzz/wireformat/fuzz_framereader -dict=build-fuzz/wireformat/seeds/agent.dict -max_len=8192 \
    -max_total_time=1800 -print_final_stats=1 \
    -artifact_prefix=build-fuzz/wireformat/artifacts/framereader- \
    build-fuzz/wireformat/work/framereader agent/fuzz/corpus/framereader build-fuzz/wireformat/seeds/framereader
```

- New inputs are written to the first directory (`work/<target>`); the committed corpus and seeds are read-only.
- `-max_len` is `4096` for `roundtrip` and `8192` for the others: room for a 4097-byte text plus several frames in `decodebody` and `framereader`, for several frames in `netstack`, and for more than the largest test descriptor (5.5 KB) in `ovfparse`.
- The dictionary is `agent.dict` for `decodebody` and `framereader`, `net.dict` for `netstack`, and `ovf.dict` for `ovfparse`. Omit `-dict` for `roundtrip`, as its input format is not CBOR.
- To utilize multiple cores, run targets in parallel or pass `-fork=N`.

In the campaigns of the [log](../fuzz/LOG.md), single-core throughput reached roughly 1,600 exec/s for `framereader`, 9,800 exec/s for `roundtrip`, 55,000 exec/s for `decodebody`, 7,000 to 15,000 exec/s for `netstack`, and 3,600 exec/s for `ovfparse`.

### Findings

libFuzzer stops on the first finding and writes it to `build-fuzz/<project>/artifacts/<target>-crash-<sha1>` (or `-leak-`, `-timeout-`, `-oom-`). Handle it as follows:

1. **Reproduce:** `build-fuzz/<project>/fuzz_<target> build-fuzz/<project>/artifacts/<target>-crash-<sha1>`
2. **Minimize:** `build-fuzz/<project>/fuzz_<target> -minimize_crash=1 -runs=100000 build-fuzz/<project>/artifacts/<target>-crash-<sha1>` writes progressively smaller `minimized-from-…` files to the working directory; the last one is smallest. (No files are written if the input is already minimal.)
3. **Fix:** Add the minimized case as a unit test and fix the bug: for the wire format in `agent/autotests/agentwireformattest.cpp`, for `netstack` in the test of the service at fault, `autotests/dhcpservertest.cpp`, `dnsservertest.cpp`, or `gatewayrespondertest.cpp`, for `ovfparse` in `autotests/ovfparsertest.cpp`.
4. **Preserve:** Copy the minimized input to the target's corpus directory, named by its SHA-1 (`sha1sum`), so future corpus tests cover it.

Target-check failures (`check failed:` on stderr) follow the same workflow unless the target invariant itself is buggy—in that case, fix the target and note it in the commit message.

### Adding to the corpus

```sh
build-fuzz/wireformat/fuzz_framereader -merge=1 -max_len=8192 agent/fuzz/corpus/framereader \
    build-fuzz/wireformat/work/framereader build-fuzz/wireformat/seeds/framereader
```

`fuzz.sh merge` runs this command. Using the committed corpus as the destination adds only inputs that provide new coverage and removes nothing. After changes to the fuzzed code, it usually adds inputs even if the run reported nothing new: libFuzzer measures coverage on the changed code and, while loading, saves inputs that cover it differently to the work directory. Because files are SHA-1-named, concurrent additions merge in Git without conflicts. Commit any new files alongside a new entry in [`fuzz/LOG.md`](../fuzz/LOG.md).

### Logging a run

Each run gets an entry at the end of [`fuzz/LOG.md`](../fuzz/LOG.md), like the entries before it:

- **Heading:** `### <date>, <occasion>`, e.g. `### 2026-12-18, after the repeated-key fix`. Runs for the same occasion share one entry.
- **First line:** Clang version, OS, Qt version, and cores per target, plus any local change to the build, such as a lowered minimum Qt version.
- **Table:** One row per target and run.
  - _Code:_ the fuzzed commit (`git rev-parse --short HEAD`), or a description while the code is not committed.
  - _Time:_ the duration passed to `fuzz.sh run`. A finding stops the run earlier; to know when, start it with `time`.
  - _Inputs run:_ `stat::number_of_executed_units` from the final statistics, in millions.
  - _Corpus:_ `+N files` from the merge's line `MERGE-OUTER: N new files …`, the corpus size after minimizing, or `—` if nothing was kept.
  - _Findings:_ `none`, or the finding in a few words.
- **Below the table:** how findings were fixed, with the fix's commit subject in italics, and what matters for the next run, such as saturation or uncovered code.

### Minimizing the corpus

```sh
mkdir -p build-fuzz/wireformat/merged/framereader
build-fuzz/wireformat/fuzz_framereader -merge=1 -max_len=8192 build-fuzz/wireformat/merged/framereader \
    agent/fuzz/corpus/framereader build-fuzz/wireformat/work/framereader build-fuzz/wireformat/seeds/framereader
rm -rf agent/fuzz/corpus/framereader
mv build-fuzz/wireformat/merged/framereader agent/fuzz/corpus/framereader
```

`fuzz.sh minimize` rebuilds the corpus as the smallest set covering the union of the existing corpus, work directory, and seeds. Because different Clang versions measure coverage slightly differently and minimization replaces files even without new findings, run it only after substantial changes to the fuzzed code and commit it separately.

### Replay as tests

Each project's `FuzzTargets.cmake` registers one replay test per target and one test that generates the seeds first; CTest enforces this dependency even when running a single target test. Each replay test runs its target once over every corpus and seed file via `replay.cpp` (using that build's compiler and flags) and fails on any invariant violation.

| Build | Seeds                | Replay tests                                                                    |
| ----- | -------------------- | ------------------------------------------------------------------------------- |
| KEMU  | `fuzzseedstest`      | `fuzzdecodebodytest`, `fuzzframereadertest`, `fuzzroundtriptest`                |
| KEMU  | `fuzznetseedstest`   | `fuzznetstacktest`                                                              |
| KEMU  | `fuzzovfseedstest`   | `fuzzovfparsetest`                                                              |
| Agent | `agentfuzzseedstest` | `agentfuzzdecodebodytest`, `agentfuzzframereadertest`, `agentfuzzroundtriptest` |

```sh
ctest --test-dir build -R fuzz --output-on-failure
build/bin/fuzzframereadertest path/to/input   # Run against a single input
```

### Coverage

```sh
cmake -S agent/fuzz -B build-fuzz/wireformat/coverage -G Ninja -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DKEMU_FUZZ_COVERAGE=ON
cmake --build build-fuzz/wireformat/coverage
LLVM_PROFILE_FILE=build-fuzz/wireformat/coverage/framereader.profraw \
    build-fuzz/wireformat/coverage/fuzz_framereader agent/fuzz/corpus/framereader build-fuzz/wireformat/seeds/framereader
# … repeat for decodebody and roundtrip
llvm-profdata merge -o build-fuzz/wireformat/coverage/all.profdata build-fuzz/wireformat/coverage/*.profraw
llvm-cov report -instr-profile=build-fuzz/wireformat/coverage/all.profdata build-fuzz/wireformat/coverage/fuzz_decodebody \
    -object build-fuzz/wireformat/coverage/fuzz_framereader -object build-fuzz/wireformat/coverage/fuzz_roundtrip \
    agent/common/wireformat.cpp
```

`fuzz.sh coverage` does this per project, over corpus and seeds (so run `fuzz.sh build` first), and also outputs annotated HTML to `build-fuzz/<project>/coverage/html/`. The report for `network` covers `dhcpserver.cpp`, `dnsserver.cpp`, `gatewayresponder.cpp`, and `ipv4frames.cpp`, the one for `ovf` covers `ovfparser.cpp`. Uncovered lines indicate missing edge cases in the seeds; for `netstack`, the DNS server's forwarding stays uncovered by design.

## When to fuzz

Fuzz on events, not on a schedule. Between runs, `ctest` replay tests guard the existing corpus.

- **Changes to `agent/common/wireformat.cpp` or a wire-format target:** Fuzz affected targets (default: 30 min each).
- **Changes to `dhcpserver.cpp`, `dnsserver.cpp`, `gatewayresponder.cpp`, `ipv4frames.cpp`, or `netstack`:** Fuzz `netstack` (default: 30 min).
- **Changes to `ovfparser.cpp` or `ovfparse`:** Fuzz `ovfparse` (default: 30 min).
- **Qt minor upgrades:** Fuzz the three wire-format targets and `ovfparse`. Behavior changes in Qt's CBOR and XML readers (see the `int64` entry in the [log](../fuzz/LOG.md)) are only caught by replay tests if an existing input triggers them.
- **Major changes (e.g., new protocol versions):** Add seeds and unit tests first, then fuzz each affected target for 1–2 hours.

**When to stop:** A target is saturated when no `NEW` lines appear and `cov:` stagnates for 10–15 minutes. Longer runs yield negligible value. For `wireformat.cpp`, saturation is typically reached within 30 minutes.
