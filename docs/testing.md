# Automated tests

KEMU uses QtTest and CTest for automated regression testing. Test sources reside in `autotests/` and run directly from the build tree without installing KEMU or launching a VM.

## Build and run

Configure a development build with tests enabled, then run the full suite:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

List available tests or run a specific suite:

```sh
ctest --test-dir build -N
ctest --test-dir build -R '^dbusdisplaytest$' --output-on-failure
```

The guest agent (`agent/`) is not part of KEMU's build. Its unit tests (`agent…test`) run in a build of their own (`cmake -S agent -B build-agent -DBUILD_TESTING=ON`); see `agent/README.md`, which also covers end-to-end tests that require a guest-like environment. A CI pipeline therefore runs two builds, KEMU and the agent; neither needs Podman or Docker.

Pipelines producing `kemu-agent` bundles for guests require a job with a container engine (plus QEMU user-mode emulation when targeting another architecture) that builds `agent/packaging/bundle` (`cmake -S agent/packaging/bundle -B build-bundle && cmake --build build-bundle`).

Use `ctest --test-dir build -V` for verbose output, or `cmake --build build --target dbusdisplaytest` to build only the D-Bus viewer test. Standard KEMU development dependencies and Qt6 Test are required.

## Test suites

| Test                        | Coverage                                                                                                                       |
| --------------------------- | ------------------------------------------------------------------------------------------------------------------------------ |
| `ovfparsertest`             | OVF descriptors, hardware and disk metadata, manifests, malformed documents, and size conversions                              |
| `xmltexttest`               | Free text for OVF export: characters XML forbids are dropped, the rest survives Qt's writer and reader unchanged               |
| `archivepathstest`          | VM names and entry paths from KEMU archives and OVA files: traversal, absolute paths, odd characters, and limits               |
| `vmstorepathstest`          | The VM store path as read and typed, and what may be removed from it: VM folders only, never through a link                    |
| `vmconfigfilestest`         | Saving `config.json` and a VM's own icon: what was there survives a write that fails, as on a full disk                        |
| `discardoverlaystest`       | Runs that discard changes: overlays and copies in `.discard/`, originals untouched, leftovers removed, read-only virtiofsd     |
| `vmquerytest`               | What the KRunner plugin finds: VMs by name or the keyword `vm`, running ones by their QEMU's `-uuid`, and how it marks them    |
| `clonejobtest`              | Clones: a folder of their own, refused if anything is in the way, removed again on failure or cancel                           |
| `templatestoretest`         | Template precedence, validation, cloud-init lookup, user templates, hidden IDs, and what an import keeps                       |
| `templatepackagetest`       | Template package round-trips, JSON imports, archive paths, and invalid packages                                                |
| `linkedclonestest`          | Clone backing references, frozen source VMs, and orphan detection                                                              |
| `diskimagechecktest`        | Disk formats, backing/data files, path restrictions, and unsafe image references                                               |
| `diskencryptiontest`        | Secret file descriptors, command-line options, password errors, and secret erasure                                             |
| `tpmstatetest`              | Encrypted TPM-state detection, key descriptors, and rekeying                                                                   |
| `ovmfvarstest`              | UEFI variable stores against the Secure Boot setting, and creating them anew                                                   |
| `uefifirmwaretest`          | QEMU firmware descriptors, the OVMF file names of distributions, and Secure Boot keys                                          |
| `isoimagebuildertest`       | The in-process ISO writer: entries, modes, symlinks, and refused paths, read back with libisofs                                |
| `guestagentmediumtest`      | The `kemu-agent` medium: bundle directories and tarballs, the newest bundle per architecture, the image, and its `install.sh`  |
| `qemucommandbuildertest`    | QEMU command lines: shell quoting, graphics devices and probes, config round-trips, and runs that write to overlays only       |
| `startupchaintest`          | VM start orchestration and process exit decisions, without launching QEMU                                                      |
| `asynchelperprocesstest`    | Helper processes: readiness, early exits, missing executables, socket timeouts, and the descriptors a child inherits           |
| `vmexitoutcometest`         | Classification of QEMU exits and crashes, and the runtime state they leave behind                                              |
| `modaldialogtest`           | Quitting waits until an open dialog is gone, nested ones too, and then happens once                                            |
| `windowopenedtest`          | Telling a main window the user opened from one that `kemu --start` keeps minimized or hidden                                   |
| `inlinemessagetest`         | Messages in dialogs: hidden until shown, and as high as their text needs when the dialog is resized                            |
| `networkdialogtest`         | What the settings of a virtual network accept: names, gateways, DHCP ranges, domains, port forwards; and when they complain    |
| `dbusdisplaytest`           | D-Bus display protocol, framebuffer updates, DMA-BUF descriptors, cursor, audio buffers, and acknowledgements                  |
| `audiolistenertest`         | Audio output and input listeners reporting a lost connection on the GUI thread, and not after their deletion                   |
| `controlconnectiontest`     | Asynchronous D-Bus control-connection teardown, pending calls, and file-descriptor ownership                                   |
| `displayconsolestest`       | Console IDs and properties from QEMU, malformed consoles, and the order of heads                                               |
| `sizematchertest`           | Same size of viewer window and guest: one request per settled size, booting, the resolution chosen in the guest, reboots       |
| `multiheadmousemappingtest` | Pointer mapping across heads: placement, clamping, detection of the guest layout, and the agent's layout                       |
| `framecapturetest`          | Reading the displayed OpenGL texture back into an image, and invalid input                                                     |
| `rendernodetest`            | The GPU the viewer draws with: every EGL device of the machine names its own render node, software rendering none              |
| `screenshottest`            | Saving a screenshot without an event loop of its own, and a viewer window closing while the dialog is open                     |
| `glibeventbridgetest`       | GLib timeouts and idle sources attached from the owning thread and from others                                                 |
| `graphicsstatustest`        | What the viewer makes of the guest's graphics report                                                                           |
| `kemuagentprotocoltest`     | `DISPLAY_LAYOUT` and `GRAPHICS_INFO` as KEMU reads them                                                                        |
| `kemuagentclienttest`       | The host end of the agent channel against a scripted agent on a socket pair                                                    |
| `guestagentclienttest`      | The qemu-guest-agent channel against a scripted agent: replies, resyncs, what the guest reports, deletion while connected      |
| `wireformattest`            | Framing, CBOR bodies, scan mode, and field access of the agent protocol (shared with `kemu-agent`)                             |
| `mimerulestest`             | Which clipboard types cross the agent port (shared with `kemu-agent`)                                                          |
| `clipboardfilestest`        | Files on the clipboard: listing, reads, receiver, and staging (shared with `kemu-agent`)                                       |
| `clipboardtest`             | Clipboard sharing through `kemu-agent` against a scripted agent, including files, images, and URI lists                        |
| `fuzz…test`                 | The corpora and seeds of the wire-format, network, and OVF fuzzers, replayed once without libFuzzer ([fuzzing.md](fuzzing.md)) |
| `virtualswitchtest`         | In-memory Ethernet framing, MAC binding, isolation between networks, and closing with debug output on                          |
| `ipv4framestest`            | The frames the services of virtual networks receive and send: ARP replies, IPv4 headers, UDP datagrams, and checksums          |
| `gatewayrespondertest`      | The gateway of virtual networks without NAT: ARP and ping for its address only, as whole IPv4 packets                          |
| `dhcpservertest`            | The DHCP server of virtual networks: leases, reserved addresses, `DECLINE` and `RELEASE`, options, and malformed messages      |
| `dnsservertest`             | The DNS server of virtual networks: the local zone, PTR, refusals, upstream forwarding, and malformed queries                  |
| `usermodenetworktest`       | User-mode networking: ports of the host that are forwarded, and those reported because something else uses them                |

Tests marked as shared with `kemu-agent` are the agent's own (`agent/autotests/`) and test code both programs share (`agent/common/`); they also run in the agent's build, with the prefix `agent`.

### D-Bus viewer tests

`dbusdisplaytest` uses a local peer-to-peer GDBus connection to exercise `QemuDisplayListener` without launching QEMU. Its 13 test cases cover software and mapped scanouts, stride and buffer validation, clipped updates, short backing files, dirty regions, `Disable`, cursor and mouse events, DMA-BUF geometry and FD ownership, deferred update replies, audio jitter prebuffering, and PCM ring-buffer wraparound.

`controlconnectiontest` exercises the asynchronous control-connection lifecycle without running QEMU. Its two test cases cover destruction during the D-Bus handshake and teardown with pending method calls, including FD ownership and suppression of callbacks after their owner is destroyed.

`audiolistenertest` connects the audio output and input listeners the same way. Their GDBus connection runs on an audio thread of its own; the test checks that a lost connection reaches the GUI thread, and nothing once the listener is deleted. Run the D-Bus suites with:

```sh
ctest --test-dir build -R '^(dbusdisplaytest|controlconnectiontest|audiolistenertest)$' --output-on-failure
```

These suites validate protocol handling and buffer management; they are **not** end-to-end graphics tests. EGL/DMA-BUF rendering, pointer capture, and reconnecting to a live QEMU instance still require manual or integration testing in a suitable desktop session.

## External tools

Most tests require no running services, though some suites invoke external host tools:

- `qemu-img`: Real disk-image checks and encrypted image verification (skipped when missing).
- `swtpm` and `swtpm_ioctl`: TPM-state rekeying (skipped if unavailable).
- `tar`: Required by `templatepackagetest` for archive fixtures.

QtTest reports skipped cases explicitly, so a passing CTest run does not guarantee that every optional integration test was executed.
