# Copy and ownership fixes: implementation and measurements

The complete approved [full proposal](copy-ownership-audit.md) was developed and validated in the canonical checkout `/home/voc/projects/snodec/snode.c`, on `perf/copy-ownership`, based on `480acc953c7231b7b125fb6dc4655ff7783a5783`. This includes `Client.h`, the queue optimization, and every remaining file in the presented ownership-and-logging diff. This report accompanies the implementation commit; integration into the default branch is recorded by Git history. No release tag or system installation is part of this change.

## Implemented scope

The governing invariant is to transfer an existing owned payload at its final unique-owner handoff, borrow only across an established synchronous lifetime, and preserve independent ownership for fan-out, retained callbacks, and asynchronous work. The accepted changes are:

- Transfer the completed HTTP body vector; parse Express JSON directly from body iterators; move final header/query values into their owning maps.
- Consume owned attributes in both injectors, preserving lvalue copying, rejected insertions, copy-only types, and the original copyability requirement.
- Borrow JSON-RPC error validation data; move owned method/params locals into dispatched messages.
- Transfer private MCP operation params and request options; borrow read-only notification/schema/input metadata and registered definitions where lifetime permits. Required retained snapshots remain independent.
- Enable MQTT broker Message moves, consume the final retained owner, and use borrowed topic suffixes during synchronous recursion. Subscriber fan-out and offline queues retain their independent payloads.
- Transfer completed output streams across the audited logging, core, HTTP, configuration, tool, and example paths; avoid allocating disabled public log-stream state.
- Reserve encoded log payloads exactly once from one representation of their ordered header/string fields, and move decoded records into worker rendering.
- Include `Client.h`: delegate its short constructor to the existing full configuration path, and provide consuming client/server HTTP factory constructors. Existing exported const-reference constructors remain. Callback parameters retain `const shared_ptr<...>&`; changing `std::forward` to `std::move` alone is not claimed as a saving.
- Apply the previously measured [queue optimization](socket-writer-queue.md), deriving unsent length from existing byte counters rather than shifting the whole remainder after each write.

Source comparison against the saved proposal accounts for every proposed file. Corrections made during validation are explicit: the attribute proxy retains a const-reference constructor alongside its consuming overload, because the proposal's by-value constructor copied copy-only attributes twice; the regression demonstrated that failure before correction. The Express middleware retains its direct `<string>` dependency. The queue's protected-buffer invariant and the extra regression tests are also retained. The modified server factory header was normalized from CRLF to LF so the repository whitespace check passes. These corrections preserve the approved behavior and ownership boundary.

## Three-way comparison

The three states are **original**, **queue-only**, and **everything fixed**. The queue-only state was preserved before applying the rest of the proposal. The original state uses those same unchanged non-queue release libraries with the original SocketWriter library saved before its edit. The final state uses the complete rebuilt libraries. Baseline DSOs are measurement artifacts, not additional source checkouts.

The builds use Clang 21.1.8, Release (`-O3 -DNDEBUG`), OpenSSL 3.6.5, spdlog 1.17.0, and epoll. The persistent build is `/home/voc/projects/snodec/build/codex/snode.c/stream-write-queue-clang-release/`; control TUI and control tests are enabled for final verification. Loaded-library paths, compiler commands, executable/library hashes, and the host/CPU configuration are preserved. Old-header baseline benchmark executables and current-header executables are distinguished where inline functions changed.

Each workload uses one warm-up and nine recorded runs per state, with execution order rotated between trials and the same two allowed CPUs. The table shows median elapsed milliseconds. Raw samples, min/max ranges, server-thread CPU where applicable, and total process CPU are preserved.

| Workload | Original | Queue-only | Everything fixed |
| --- | ---: | ---: | ---: |
| Queue/discard sink, 16 MiB, 16 KiB writes | 240.349 | 6.167 | 6.381 |
| Queue/discard sink, 16 MiB, 4 KiB short writes | 924.931 | 6.855 | 6.662 |
| TCP burst, 16 MiB | 253.546 | 24.139 | 24.211 |
| TLS burst, 16 MiB | 295.910 | 29.517 | 29.297 |
| TCP bounded streaming, 16 MiB | 20.018 | 20.002 | 19.974 |
| TLS bounded streaming, 16 MiB | 25.771 | 25.708 | 25.668 |
| TCP burst, 64 KiB | 0.801 | 0.805 | 0.812 |
| TLS burst, 64 KiB | 43.471 | 43.153 | 43.463 |
| Complete async logging pipeline, 2,000 messages | 5.685 | 5.705 | 5.473 |

The network workload and timing boundaries match the queue report: real IPv4 loopback SNode.C servers, an independent receiver, SHA-256 verification, and acknowledgement. Timing starts before enqueue and ends at receipt of acknowledgement; setup and TLS handshake are excluded. Receiver work and socket waiting are included. Bounded streaming respects 64 KiB/32 KiB high/low watermarks. The discard sink executes the actual queue/event loop with an overridden write that accepts a bounded count; it is an isolation measurement, not network throughput.

The logging workload sends 2,000 formatted records with a 256-byte argument through the real asynchronous backend, including producer formatting/encoding, queueing, worker decoding/rendering, file output, shutdown, and complete draining. Output order, message contents, and line count are verified after timing. Logger/thread setup and verification are excluded. File writes are included; no explicit `fsync` is added. Queue-only and original use the same original logger implementation. The full diff reduces the logging median by approximately 4% relative to queue-only in this workload, with overlapping ranges and scheduling outliers; this is a modest workload-specific result, not a universal logging-speed claim.

The queue accounts for nearly all improvement in the large-burst network workload. The remaining ownership fixes do not materially change its measured elapsed time. Small transfers and bounded streaming also show little elapsed-time change. The original TLS burst range is 254.308–306.789 ms, queue-only 29.155–71.195 ms, and final 28.880–31.192 ms; medians are not latency bounds. The approximately 43 ms small-TLS elapsed time occurs with approximately 0.2 ms of server CPU in every state. Its waiting/peer-side cause was not profiled. CPU and elapsed time are reported separately rather than treating wall-minus-CPU as a particular syscall's wait.

## Public-boundary allocation and ownership checks

Inputs and initialization are outside each allocation-counting interval. The same 1 MiB inputs are used. These establish actual allocation/copy behavior; they do not prove an application-wide speedup.

| Operation | Original | Queue-only | Everything fixed |
| --- | --- | --- | --- |
| SingleAttributeInjector owned 1 MiB value | 1 payload copy; 4 allocations / 1048655 bytes | Same | 0 payload copies, 1 move; 3 allocations / 79 bytes |
| MultibleAttributeInjector owned 1 MiB value | 1 payload copy; 5 allocations / 1048735 bytes | Same | 0 payload copies, 1 move; 4 allocations / 159 bytes |
| MQTT Message rvalue construction | 3 allocations / 1048675 bytes; separate payload storage | Same | 0 allocations; original payload storage transferred |
| JSON-RPC validation with 1 MiB error data | 11 allocations / 1049073 bytes | Same | 3 allocations / 96 bytes |
| Disabled public debug stream | 1 allocation / 416 bytes | Same | 0 allocations |

The existing MQTT types::String move remains an allocation-free control. Large-result JSON-RPC validation remains at two allocations / 64 bytes. All payload/validation outcome checks pass. The HTTP factory regression confirms zero callback target copies for the consuming paths, required copies for borrowed callbacks, and capture lifetime until factory destruction. The attribute regression also verifies that copy-only borrowed attributes still copy exactly once.

The actual final encoder and original encoder produce identical bytes in 6,912 combinations of optional fields, render modes, message formats, empty/short/long strings, and embedded NUL data. The isolated 1 MiB encoder check changes from five allocations to one. The earlier direct memmove measurement remains in the queue report; its instrumented timings are not mixed into the uninstrumented comparison.

## Verification

- The complete release build, applications, libraries, Curses control UI, and control tests succeed. Compiler/IWYU advisory output, including vendored-validator warnings, is preserved; success is not a warning-free claim.
- All 234 selected affected framework tests pass. They cover HTTP/Express parsers and middleware, callback ownership, logging output/filtering/cache/disabled paths, MQTT validation/lifecycle/retained/fan-out ownership, JSON-RPC framing/batches/reentrancy, MCP schemas/registration/tasks/progress/subscriptions/input/replay and both protocol eras, plain/TLS transport/drain/shutdown, stdio, and affected utilities. All 15 control-tool tests pass: 249 distinct selected tests in total. The final Express dependency correction was rebuilt and the Express-labelled cases rerun successfully.
- The new copy-only attribute regression failed on the proposal's by-value proxy before its constructor correction, then passed. Owned rvalues, borrowed values, overwrite/rejection behavior, short writes/retries, and callback lifetimes remain checked at public boundaries.
- A real installed mqttcli published QoS 1 to a real installed mqttbroker with the rebuilt framework libraries selected through the loader path. PUBLISH and PUBACK were observed, client exit was zero, and both processes stopped. The broker's SIGINT exit value was 254, matching the original experiment. This is a compatibility smoke check; its launch timing is not used as a controlled performance result.
- Task-relevant formatting and `git diff --check` pass. The canonical formatting baseline and repository-specific CMake discovery integration remain self-contained.

The measurement claims above are restricted to their recorded paths. No claim is made that every protocol, platform branch, workload, or deployed application is faster, or that every theoretically avoidable copy has been removed. Required fan-out/async ownership and the audit's rejected cosmetic or unsafe suggestions remain intact.

## Compatibility, accounting, and handover

No class data member or virtual interface is added by these fixes. Existing public HTTP factory constructors remain available, and callback signatures remain unchanged. The queue's protected `writePuffer` representation does change: subclasses must use the existing queued-minus-sent counters for pending length, as documented in its header. This is an intentional breaking change to the protected interface, approved for development integration. The user subsequently selected `v4.0.0` as the starting baseline for consumer-action versioning: C requires no consumer action, B requires relinking, and A requires rebuilding. This report records the optimization stage; the separately authorized release metadata sets VERSION to 4.0.0 and the framework SOVERSION derives as 4. No installed package was changed.

Production C++: +355/-288 physical lines, net +67. Test code/build definitions: +404/-3, net +401, including new ownership/lifetime/fan-out tests. Counts include comments and the server-factory header's line-ending normalization. Growth comes from the approved consuming interfaces, one encoding-size representation/reservation, delayed queue compaction, and preserving copy-only behavior; existing Client.h setup duplication was deleted. Formatting/build-path documentation is accounted separately. Earlier performance-analysis changes were preserved.

Preserved local evidence is `local/docs/performance/copy-ownership-implementation-2026-12-04/` (ignored by Git). It contains exact proposal coverage, the applied diff, compiler/build/test logs, allocation probe sources/results, original and queue-only DSOs, three-way benchmarks and raw samples, encoder checks, loader paths, hashes, and the MQTT exchange logs. The persistent release build contains the validated executables and libraries. Temporary full-ownership artifact/build directories were removed after evidence preservation. The local verification snapshot records the pre-commit measurement state; subsequent commit/merge/push identifiers belong to the handover and Git history.
