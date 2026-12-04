# Logging performance analysis and fixes

Analysis date: 4 December 2026. Status: all three findings are fixed in the approved full diff on `perf/copy-ownership`. The original measurements below remain historical; [the implementation report](../performance/copy-ownership-implementation.md) records the release-build comparison of original, queue-only, and fully optimized states.

The subsequent [SNode.C copying and ownership audit](../performance/copy-ownership-audit.md) extends the investigation across the framework while keeping the three logging findings below as their authoritative record.

The MQTTBroker and MQTTCli profiling experiment identified an unintended record copy, repeated allocation while encoding records, and a message-buffer copy during stream finalization. These are candidates for reducing work within the existing logging architecture. Native measurements show record encoding and spdlog posting taking comparable time in this small Debug-build workload; the experiment does not establish a spdlog defect or overall framework throughput.

## Scope and measurement conditions

The inspected SNode.C source snapshot is `480acc953c7231b7b125fb6dc4655ff7783a5783` on `master`, version 3.3.5. The MQTTSuite snapshot is `2098740f80096810424003fc90068ea29e5d78ec`, version 1.2.3. The installed logging library uses spdlog 1.17.0 and was built in Debug configuration with `-g` and no optimization flag. The installed executable and logger-library build IDs are preserved with the local evidence; source inspection alone is not proof of an installed binary's exact source revision.

Each exchange used a fresh broker bound to an isolated IPv4 loopback port, one QoS 1 publish from mqttcli, debug logging enabled, and all unused broker listeners disabled. Both applications read `/dev/null` as configuration. The client received PUBACK and exited normally; the broker then stopped on SIGINT and wrote its session store. All eight final comparison exchanges succeeded, and their processes and listening ports were verified stopped.

The comparison consists of three unmodified native exchanges, three exchanges with sparse native timing probes, one focused uftrace exchange, and one additional native exchange counting record copies. It includes startup and shutdown rather than a sustained workload after connection establishment. It covers the logging path, not a framework-wide copy/move audit.

The focused recording used uftrace v0.19 with dynamic instrumentation and nested library-call tracing:

```text
uftrace record --no-event --no-sched --num-thread=2 --color=no \
    -P . -l -D 14 -F logger::Logger::emitSemantic \
    -d <trace-directory> <application> <application-options>
```

The sparse native probes used a temporary `LD_PRELOAD` helper that forwards calls to the existing installed implementations. Monotonic timestamps surround `Logger::emitSemantic`, `encodeRecord`, spdlog `post_log`, and queue `enqueue`; the additional copy check also measures the existing `LogRecord` copy constructor. These are inclusive boundary durations with timer and nested-probe overhead, not overhead-free measurements.

## Native measurements

The following means are weighted by call count across the three native timing runs. `post_log` includes queue insertion; the rows overlap and must not be added together.

| Average inclusive duration per call | MQTTBroker | MQTTCli |
| --- | ---: | ---: |
| `Logger::emitSemantic` | 5.485 us | 4.551 us |
| `SpdlogBackend::Impl::encodeRecord` | 1.859 us | 1.758 us |
| spdlog `thread_pool::post_log` | 1.644 us | 1.525 us |
| spdlog queue `enqueue` | 1.260 us | 1.231 us |

The unmodified client process took 31.7 to 37.0 ms across three launches. The focused uftrace client launch took approximately 1050 ms, including tracer setup. These complete-process measurements include startup, connection establishment, publishing, acknowledgement, and shutdown; they are not isolated message-processing latencies.

The earlier MQTT-filtered depth-4 profile attributed approximately 64% of recorded Self time to logging-named symbols and approximately 121 to 146 us per call to `Sink::operator()`. That wrapper had no recorded children, so its Self time included unrecorded callback work. The native boundary measurements are much smaller. Neither the earlier percentages nor a comparison of differently scoped averages establishes that native MQTT processing is cheaper than logging.

The focused trace found rapid queue-capacity predicate checks rather than evidence of waiting for queue capacity. This short workload does not qualify behavior under sustained load or contention.

## Record ownership and data flow

The caller materializes an owned `LogRecord`. The sink and callback forward records using moves, while the backend borrows a record through `const LogRecord&` for encoding. The encoder assembles a contiguous payload; spdlog copies that payload into queue-owned storage so it survives the caller. The worker decodes owned strings and renders the record.

The ownership invariant is that a locally owned decoded record can transfer into rendering without another deep copy. Borrowed views must not outlive their owners. Encoding independent strings into one contiguous payload and transferring that payload through spdlog's message API require byte copies under the current interface; adding `std::move` does not remove those serialization and lifetime requirements. Returning the encoder's local payload already permits return-value optimization or a move.

## Findings from the original profile

### Unintended copy of the decoded record

- [x] Removed the decoded-record copy and validated rendered output and asynchronous draining.

In [`SpdlogBackend.cpp`](../../src/log/detail/SpdlogBackend.cpp), `updateWorkerLogger` declares `const auto decoded = decodeRecord(message)` and then passes `std::move(decoded->record)` to `renderRecord(LogRecord record, ...)`. The const local produces a const rvalue; the by-value renderer consequently copies the record. Disassembly of the installed library confirms a `LogRecord(const LogRecord&)` call in the worker callback.

Proposed correction: make the decoded local non-const so the existing move expression transfers ownership. This changes neither the queue nor the public API and is line-count neutral at the expression level. The expected benefit belongs to worker processing and drain time, not directly to caller-side `Sink::operator()` time. The size of the benefit remains unmeasured.

Validation must preserve text and JSON output, formatted arguments, optional fields, hex dumps, terminal output, and async shutdown draining. Use populated records with long strings and argument vectors to expose the copy cost, and compare the worker path and complete message workload before and after the change.

### Repeated allocation of the encoding buffer

- [x] Added exact reservation from one header/string representation; validated byte-identical encoding in 6,912 cases and the complete logging pipeline.

In `SpdlogBackend::Impl::encodeRecord`, an empty `std::string payload` receives repeated primitive and string appends without a capacity reservation. In the focused client trace, 58 of 103 encoded records caused three `_M_create`/`operator new` calls each, and the remaining 45 caused four each. Every record made 19 to 34 string-append calls. Buffer growth can allocate and copy the already encoded prefix repeatedly.

Evaluate reducing growth allocations within the existing encoder. Keep one authority for field layout and avoid duplicating serialization policy merely to calculate capacity. Do not select an arbitrary fixed capacity from this small sample. Any solution with net production-code growth requires the owner's approval before implementation under the engineering instructions.

Validation must preserve the encoded representation and decoded values for populated and absent optional fields, empty and large messages, formatted arguments, and hex dumps. Compare allocations, allocated bytes, encoding duration, and the complete producer-to-worker path using a recorded baseline. Fewer allocations alone do not prove an application speedup.

### Copy of the message buffer during stream finalization

- [x] Transfer completed stream buffers at their final uses; preserve exactly-once and disabled-stream behavior.

In [`SemanticLogger.cpp`](../../src/log/SemanticLogger.cpp), `LogStream::~LogStream` and the flush performed by move assignment call `stream.str()` on an lvalue. That overload copies the message buffer into a string. C++20 provides an rvalue `str()` overload that can transfer the buffer, and the stream is about to be destroyed or replaced in these two paths.

Evaluate using the rvalue overload at those ownership-transfer points. This is a separate opportunity from the binary encoder; its native performance benefit has not been measured. Preserve exactly-once emission, disabled-stream behavior, and move-assignment semantics. Test long messages as well as messages using short-string storage, and verify identical rendered output.

## Follow-up measurement gate

Make one coherent change at a time. Record a representative baseline with repeated publishes after connection establishment, the required production logging level, and the intended optimized build. Reuse the same workload and logging destination after each change. Measure producer work, worker rendering and output, queue waiting, draining, and complete-path throughput and latency separately. Keep required functionality and interfaces unchanged, and report production and test line changes separately for implementation work.

## Preserved evidence

The repository-local evidence directory is `local/docs/logging/performance-analysis-2026-12-04-evidence/`. It is intentionally excluded from Git by the existing `/local/` rule. The note above contains the conclusions and measurements independently of those local files; the evidence is not published with the note.

The local evidence preserves the measurement summary and verification JSON, the two original MQTT timing reports with the manually calculated Self time per Call column, the focused logging reports, installed-binary metadata, native timing results, exact exchange commands, and the diagnostic helper sources. Raw uftrace recordings remain in `/tmp/codex/artifacts/mqttsuite/uftrace-publish-sZdxRV/publish-exchange/` and `/tmp/codex/artifacts/mqttsuite/uftrace-spdlog-LfwhMN/focused-1/`; these temporary paths may be cleaned after review. The temporary native probe build is `/tmp/codex/build/mqttsuite/uftrace-spdlog-LfwhMN/` and can be removed after review; no system installation was performed.
