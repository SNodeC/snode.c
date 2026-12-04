# SocketWriter queue optimization

Measured on 2026-12-04 against commit `480acc953c7231b7b125fb6dc4655ff7783a5783`, in `/home/voc/projects/snodec/snode.c` on branch `perf/stream-write-queue`. This records the queue stage of the [copy and ownership audit](copy-ownership-audit.md). The branch has since been renamed to `perf/copy-ownership` and includes the complete approved proposal; see [the three-way implementation report](copy-ownership-implementation.md).

## Invariant and implementation

Only unsent bytes contribute to backpressure, drain notifications, write activation, and delayed shutdown. Their authoritative count is the existing unsigned difference `totalQueued - totalSent`. This remains valid across counter wraparound while the outstanding queue fits in the counter type.

Previously, `SocketWriter::doWrite()` erased the sent prefix of its vector after every successful write. Each erase shifted every remaining byte. A 16 MiB queue sent in 16 KiB writes consequently shifted 8581545984 bytes just through prefix erasure.

The writer now sends from the unsent suffix. Successful writes advance the existing sent counter. It compacts before an append needs more tail space, or when the existing capacity-shrinking threshold is reached. The capacity-release request on an empty queue remains. All queue-length consumers use the unsent count. No data member or virtual function is added.

This changes the meaning of the protected `writePuffer` storage: it can include a consumed prefix, so its physical size is not the pending-byte count. The installed header documents the invariant. All in-repository direct uses were checked; the test fixture now reports pending bytes through the existing counters. External subclasses that directly inspect or mutate `writePuffer` need review. Unchanged class layout and the successful old-header consumer run do not establish compatibility of arbitrary subclass assumptions; this protected-contract change must be considered under the repository's release compatibility policy before release.

Compaction and shrinking still cost memory movement. The result does not promise constant-time appending or remove copies required to own caller-provided data. Tight alternating appends and short writes can still trigger compaction. The measured benefit below concerns the specified burst and bounded-streaming workloads.

## Measurement method

The baseline was built and measured before applying the production change. Its original stream library was preserved. After rebuilding, the same benchmark executable alternated between the original and modified libraries using `LD_LIBRARY_PATH`; `ldd` output and executable/library SHA-256 hashes were recorded. This also exercised an executable compiled against the original header with the modified library. There was no additional checkout, installation, or uftrace instrumentation in the timed runs.

Configuration: Clang 21.1.8, Release (`-O3 -DNDEBUG`), OpenSSL 3.6.5, spdlog 1.17.0, epoll, logging disabled, two fixed allowed CPUs. The documented persistent build is `/home/voc/projects/snodec/build/codex/snode.c/stream-write-queue-clang-release/`. The build enables apps because the existing test configuration references app targets even when only the relevant tests are built.

The network benchmark uses real SNode.C IPv4 loopback servers with plain TCP and TLS, plus an independent blocking receiver thread. Each received payload is checked with SHA-256 and acknowledged with `DONE`. Timing starts immediately before the initial enqueue and ends when the server receives that acknowledgement. Connection establishment, TLS handshake, certificate generation, and payload construction are excluded. Receiver digest computation, copying, syscalls, event-loop work, and socket waiting are included. The server socket send buffer is requested as 65536 bytes; the actual kernel buffer policy is unchanged.

Burst mode queues the complete payload at once. Bounded mode submits 16 KiB blocks until the 64 KiB high watermark is reached and resumes at the 32 KiB low watermark. This provides a control for callers already respecting backpressure. A separate discard-sink benchmark executes the actual SocketWriter and event loop but overrides the system write to accept a bounded byte count; it isolates queue/event-loop cost and is not network throughput.

An initial baseline used one warm-up and five recorded runs per workload. The comparison below uses one warm-up per library and nine recorded runs per library, alternating which library runs first. Values are medians, in milliseconds. Raw samples and min/max ranges are retained. The change was not evaluated as an MQTT broker/client benchmark or a general application-wide speedup.

| Workload | Wall before | Wall after | Server CPU before | Server CPU after |
| --- | ---: | ---: | ---: | ---: |
| Discard sink, 16 MiB burst, 16 KiB writes | 240.771 | 6.272 | 240.183 | 6.275 |
| Discard sink, 16 MiB burst, 4 KiB short writes | 926.022 | 6.642 | 924.159 | 6.637 |
| TCP, 16 MiB burst | 253.328 | 24.387 | 248.870 | 10.374 |
| TLS, 16 MiB burst | 257.136 | 29.514 | 253.789 | 16.829 |
| TCP, 16 MiB bounded streaming | 20.047 | 19.976 | 5.688 | 5.158 |
| TLS, 16 MiB bounded streaming | 25.799 | 25.666 | 11.077 | 10.663 |
| TCP, 64 KiB burst | 0.802 | 0.808 | 0.109 | 0.107 |
| TLS, 64 KiB burst | 43.537 | 43.392 | 0.195 | 0.195 |

The measured 16 MiB burst elapsed-time ratios are 10.39× for TCP and 8.71× for TLS. Bounded streaming and the 64 KiB controls show little elapsed-time change; their small median differences are not evidence of a meaningful latency improvement. The optimized large burst is still slower than bounded streaming in these runs.

Server CPU is measured with `CLOCK_THREAD_CPUTIME_ID`; total process CPU is also retained in the raw results. CPU time excludes time when the thread is not scheduled, whereas elapsed time includes receiver work and waiting. Subtracting these measurements does not isolate a particular syscall's wait time. For example, the approximately 43 ms small TLS transfer uses about 0.2 ms of server CPU in both versions, so its elapsed time is dominated by work/waiting outside server CPU execution. The specific cause was not profiled. TLS burst ranges also contain approximately 40 ms tails in both versions; see the raw distributions rather than treating medians as bounds.

## Direct copying check

A separate, untimed interposition run counted process-wide dynamic `memmove` calls of at least 4096 bytes while draining the 16 MiB discard-sink burst in 16 KiB writes:

| Measurement | Before | After |
| --- | ---: | ---: |
| Counted calls | 1023 | 9 |
| Counted bytes | 8581545984 | 16596992 |

The baseline count exactly matches the prefix-erasure byte model. These counters do not include inline memory movement, small calls, `memcpy`, or every allocation/shrink cost. Instrumented elapsed times are excluded from the timing comparison.

## Verification and accounting

The 22 selected writer, drain, context-lifecycle, plain/TLS shutdown, TLS failure/state-machine, helper-ownership, and TLS source-compatibility tests passed before and after the change. The extended writer regression also passed on the original implementation before production editing. It checks ordered binary data across short writes, EAGAIN/EINTR retries, appending during a partial drain, blocked write activation, and queued shutdown. Existing watermark, reentrant drain, closure, error, and accounting assertions remain.

The stdio backend is also rebuilt because it shares this base writer; all 19 selected descriptor/connection/endpoint tests pass, bringing final verification to 41 tests. Exact results are retained in the evidence directory. Formatting checks and `git diff --check` pass. Tests are from the identifiable local release build; no installation, CI, or publication was performed.

Production C++: +25/-13 physical lines, net +12, including the two-line protected-buffer invariant comment. Tests: +55/-3, net +52. The growth consists of one private query over existing counters and deferred compaction at enqueue; it introduces no parallel queue state. The user approved applying this queue proposal. Build-path documentation was added to `AGENTS.md`; the three divergent style settings were removed from `.clang-format` to restore the requested canonical baseline. Repository-specific CMake file-discovery adjustments remain documented rather than replacing their integration.

The existing logging-analysis edits were preserved. No commit, push, PR, tag, or installed binary was created or changed during the queue-only measurement stage. Subsequent integration is recorded in the complete implementation report and Git history.

## Evidence

Preserved local evidence: `local/docs/performance/socket-writer-queue-2026-12-04/` (ignored by Git). It contains the benchmark and interposition sources, compilation/run scripts, initial and paired raw samples, summaries, CPU/toolchain/configuration metadata, source and binary hashes, loaded-library paths, test/build logs, and the original stream library. Raw timing samples include the correctness result and byte count for every transfer. The persistent release build contains the benchmark executable and modified libraries.
