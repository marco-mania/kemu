## Fuzzing log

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
| ------------- | ---------- | ------ | ------------ | ---------- | -------- |
| `decodebody`  | `7b3635fd` | 15 min | 31.1 million | +115 files | none     |
| `framereader` | `7b3635fd` | 15 min | 1.2 million  | +25 files  | none     |
| `roundtrip`   | `7b3635fd` | 15 min | 6.0 million  | +22 files  | none     |

All targets saturated: no `NEW` lines, no `cov:` growth. The merge still added inputs covering the changed code.

### 2026-12-19, first runs of `netstack`

Clang 18.1.3 on Ubuntu 24.04, one core. Qt 6.4.2 (with the fuzz build's minimum Qt version temporarily lowered locally).

| Target     | Code                     | Time  | Inputs run   | Corpus | Findings                                 |
| ---------- | ------------------------ | ----- | ------------ | ------ | ---------------------------------------- |
| `netstack` | before the gateway fixes | 17 s  | 0.26 million | —      | ping with another IP version got a reply |
| `netstack` | with the gateway fixes   | 5 min | 2.2 million  | —      | none                                     |

Replaying the seeds showed that the gateway answered ARP with a malformed reply: fixed in _gateway: answer ARP with a well-formed reply_. The first run found that it answered ping for any IP version; it did the same for fragments. Both are fixed in _gateway: answer ping only for whole IPv4 packets_, and the target checks for fragments since. No corpus was kept from these runs.

### 2026-12-19, second run of `netstack`

Clang 23.1.7 on Arch Linux, Qt 6.12.1, one core.

| Target     | Code      | Time   | Inputs run   | Corpus     | Findings |
| ---------- | --------- | ------ | ------------ | ---------- | -------- |
| `netstack` | `63009e7` | 15 min | 10.1 million | +448 files | none     |

### 2026-12-20, first runs of `ovfparse`

Clang 18.1.3 on Ubuntu 24.04, one core. Qt 6.4.2 (with the fuzz build's minimum Qt version temporarily lowered locally).

| Target     | Code                    | Time   | Inputs run  | Corpus    | Findings                                  |
| ---------- | ----------------------- | ------ | ----------- | --------- | ----------------------------------------- |
| `ovfparse` | before the exponent fix | < 1 s  | 85          | +1 file   | a unit exponent beyond `int` counted as 0 |
| `ovfparse` | with the exponent fix   | 5 min  | 1.2 million | —         | none                                      |
| `ovfparse` | with the exponent fix   | 30 min | 6.5 million | 758 files | none                                      |

The units check found that `quantityToBytes()` took `byte * 2^4294967296` as a unit of one byte, as `toInt()` gives 0 for exponents beyond `int`: fixed in _ovf: refuse unit exponents beyond int_; the minimized input is in the corpus. Not saturated after 30 minutes: coverage still grew a minute before the end. Corpus and seeds cover 96% of the lines of `ovfparser.cpp`; of what the target can reach, only disks that refer to a file instead of a disk (`ovf:/file/…`) stay uncovered, for want of a test descriptor.

### 2026-12-20, second run of `ovfparse`

Clang 23.1.7 on Arch Linux, Qt 6.12.1, one core.

| Target     | Code      | Time   | Inputs run  | Corpus    | Findings |
| ---------- | --------- | ------ | ----------- | --------- | -------- |
| `ovfparse` | `31a09de` | 20 min | 6.5 million | +83 files | none     |

### 2027-01-02, after moving the IPv4 frames to one file

Clang 18.1.3 on Ubuntu 24.04, two cores, one run each. Qt 6.4.2 (with the fuzz build's minimum Qt version temporarily lowered locally).

| Target     | Code                  | Time       | Inputs run  | Corpus    | Findings |
| ---------- | --------------------- | ---------- | ----------- | --------- | -------- |
| `netstack` | with `ipv4frames.cpp` | 2 × 19 min | 7.7 million | +77 files | none     |

Nearly saturated: `cov:` stayed the same in the second half, with a few `NEW` lines left. With the new inputs, the corpus covers all of `ipv4frames.cpp`.
