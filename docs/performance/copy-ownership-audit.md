# SNode.C copying and ownership audit

Audit date: 4 December 2026. Scope: SNode.C source and its examples and tools, excluding MQTTSuite and vendored implementations. Status: the approved full proposal is applied on `perf/copy-ownership`, including `Client.h`. The descriptions below refer to the original source snapshot; final implementation, tests, and three-way measurements are recorded in [the implementation report](copy-ownership-implementation.md).

The strongest findings remove complete HTTP-body or JSON-tree copies, repair an rvalue storage path that currently copies, or avoid repeated movement of queued bytes. A missing `std::move` is not sufficient evidence of a performance issue. Each recommendation below identifies owned data that can actually transfer, or a copy that can disappear while preserving the original owner and its lifetime.

## Coverage and source snapshot

The baseline is SNode.C commit `480acc953c7231b7b125fb6dc4655ff7783a5783`, on the existing `docs/logging-performance-analysis` branch. Existing uncommitted logging documentation was preserved. The inventory contains 1022 non-test C++ source and header files, totaling 127089 physical lines including comments, across core, net, web, express, iot, jsonrpc, mcp, database, log, utils, tools, examples, and the two public logging headers. Vendored CLI11 and the JSON schema validator implementation were excluded; their interfaces were inspected where relevant. Nineteen test and fixture files under `src/tools` were inventoried separately rather than counted as production audit coverage.

A fresh Clang 21 configuration generated compilation commands for 439 translation units. All 439 completed the focused clang-tidy pass without compilation errors. Checks covered unnecessary copies, const moves, automatic moves, range copies, vector growth, unused rvalue transfer, value parameters, and use after move. The native configuration includes both installed-facing library code and SNode.C's own applications. The 87 unique diagnostic lines are leads, not 87 accepted defects; template instantiations and declarations produce duplicates, and several suggestions are invalid or offer no relevant saving.

Three additional source files outside the selected native targets passed supplemental checks: the dormant MQTT `BinaryData.cpp` and `StringPair.cpp` implementations and the alternative non-Curses UI implementation. The separate Express compatibility server could not complete its supplemental check because it still references undeclared legacy logging macros. No compatibility code was added to make it pass. Headers were included through the native translation units and scanned for ownership patterns; uninstantiated templates and inactive platform branches do not have equivalent compiler coverage. This is a source and ownership audit with selected runtime probes, not a runtime trace of every possible framework workflow.

The native pass completed at 15:46:30 CET. An unrelated edit to `src/web/http/client/Client.h` appeared at 15:53:20 CET, after that pass. It was left untouched. The successful compiler results apply before that edit and do not validate its changed forwarding types. All other production sources remained unchanged by this audit.

## Verified allocation and ownership probes

A temporary diagnostic executable called the actual attribute-injector headers and installed SNode.C 3.3.5 MQTT, JSON-RPC, and logging libraries. It counted replacement `operator new` calls around each operation; the 1 MiB inputs and library initialization were constructed before counting. These results establish allocation and copying behavior, not end-to-end speedups or peak memory usage.

| Operation | Allocations | Allocated bytes | Observed outcome |
| --- | ---: | ---: | --- |
| Store a 1 MiB tracked rvalue in `SingleAttributeInjector` | 4 | 1048655 | One copy, zero moves; source still owns its full payload |
| Store the same-sized rvalue in `MultibleAttributeInjector` | 6 | 1048766 | One copy, zero moves; source still owns its full payload |
| Construct MQTT broker `Message` from an rvalue with a 1 MiB payload | 3 | 1048675 | Source remains populated; destination uses different payload storage |
| Construct existing MQTT `types::String` from an rvalue | 0 | 0 | Control demonstrating an existing effective move path |
| Validate a JSON-RPC error response containing 1 MiB of error data | 11 | 1049073 | Valid response accepted; large error subtree copied during validation |
| Validate a response with 1 MiB in `result` instead | 2 | 64 | Valid response accepted; no payload-sized validation allocation |
| Create, use, and destroy a disabled public debug stream | 1 | 416 | Debug level disabled; state allocated despite no emission |

All probe outcome checks passed. The probe was compiled with GCC 16.2.0, C++20, `-O2 -g -Wall -Wextra -Werror`; actual compiler version and library provenance are preserved in local evidence. This does not turn the installed Debug libraries into an optimized framework build.

## Payload and JSON copies to address first

### Completed HTTP body is copied before ownership transfer

- [x] Investigate and fix the handoff in [`Parser.cpp`](../../src/web/http/Parser.cpp#L225).

`readContent` moves the completed decoder's vector into local `chunk`, then copies the entire range into `Parser::content` with `insert`. Source tracing found that `content` is cleared by reset and populated only at this completed-body handoff. Both request and response parsers subsequently move it into the delivered body. The intermediate full-body copy is therefore unnecessary for this path: the completed vector already owns exactly the data required by the next owner.

For a body of N bytes, the current handoff copies N bytes into another vector, independently of the already necessary receive and decoding work. A move of the completed vector into `content` would remove that intermediate allocation and byte copy without changing the public callback interface. Preserve identity and chunked decoding, empty bodies, parser reuse, body limits, and pipelined-message handling. Existing boundary coverage is in `HttpMessageParserTest.cpp`.

### Attribute injection copies supplied rvalues

- [x] Repair ownership transfer in [`AttributeInjector.h`](../../src/utils/AttributeInjector.h#L80).

Both injector classes accept `const Attribute&&`, and `AttributeProxy` accepts only `const Attribute&`. Even `setAttribute<T>(std::move(value))` consequently copies into the proxy. The runtime probe confirms one complete 1 MiB copy and zero moves for each injector. Express JSON middleware exercises this ownership path with a freshly parsed JSON value.

The invariant is that a successfully inserted owned rvalue may transfer into the stored attribute, while lvalues retain copy semantics and rejected insertions do not consume their arguments. Changing only a call site to `std::move` cannot fix the const rvalue and copying proxy. Reshape the existing overload and proxy-construction path together, keeping one storage implementation. Preserve explicit template arguments, subkeys, overwrite behavior, failed insertion, and attribute lifetime after caller destruction. The current copyability requirement on attribute types is a separate API contract and should not be expanded incidentally.

### Express JSON parsing creates an unnecessary body-sized string

- [x] Remove the intermediate representation in [`JsonMiddleware.cpp`](../../src/express/middleware/JsonMiddleware.cpp#L61).

The middleware converts the request's `vector<char>` body into a temporary `std::string`, then parses it as JSON. The installed nlohmann JSON interface supports iterator-range parsing. Parsing the existing bytes directly can remove one N-byte temporary without consuming the request body or changing its availability to later middleware. This is separate from the attribute-storage copy above. Validate identical parsed attributes and the existing behavior for empty, invalid, binary-containing, and large inputs.

### JSON-RPC response validation copies the error subtree

- [x] Eliminate the validation snapshot in [`JsonRpc.cpp`](../../src/jsonrpc/JsonRpc.cpp#L159).

`isResponse(const json&)` obtains `error` through `value("error", json())`, copying the complete object including arbitrary `error.data`, although validation only reads its type, code, and message. The public-boundary probe allocated approximately 1 MiB for a 1 MiB error-data payload; its large-result control allocated only 64 bytes. The borrowed input's lifetime already covers this synchronous validation, and no user callback is invoked inside it. Inspect the existing object's fields without cloning its subtree. The existing const-reference parameter is correct; changing or moving that parameter is not the optimization. Preserve all absent-field and invalid-type outcomes in `JsonRpcTest.cpp`.

### JSON-RPC dispatch copies already owned locals again

- [x] Review terminal transfers in [`JsonRpc.cpp`](../../src/jsonrpc/JsonRpc.cpp#L206).

`dispatch` creates an owned optional JSON `params` snapshot and an owned `method` string, both const, and then copies them into either a typed request or a typed notification. Exactly one branch consumes those locals and neither is needed afterward. Allowing those already owned locals to move into the selected message can remove the additional tree and string copies while retaining the typed message's independent ownership. Do not remove the typed message's lifetime guarantees: incoming requests may be retained and handlers may reenter the engine. Validate requests, notifications, batches, asynchronous replies, and reentrant callbacks.

### MCP request preparation copies params out and back

- [x] Review the owned-local round trip in [`client/Mcp.cpp`](../../src/mcp/client/Mcp.cpp#L509).

`send(Operation operation)` starts with `Json params = operation.params`, augments the copy, then assigns it back with `operation.params = params`. It subsequently moves the operation into the pending-operation map and moves the wire params into the JSON-RPC request. Two owners are needed at that final boundary, but the initial clone is not needed while the operation is still a private owned local: transferring its params out for augmentation leaves no externally visible operation state to preserve. Keep the final retained snapshot and wire request independent. Validate metadata, progress tokens, both protocol eras, task augmentation, exceptions before insertion, and response/task correlation. A whole params tree can be saved here without changing a public reference parameter.

## Transport queue copying

- [x] Measure and reduce the demonstrated queue cost in [`SocketWriter.cpp`](../../src/core/socket/stream/SocketWriter.cpp#L120). The approved implementation, measurements, compatibility considerations, and verification are recorded in [SocketWriter queue optimization](socket-writer-queue.md). Other audit findings remain independent.

After every successful bounded write, the vector erases its sent prefix and shifts all remaining bytes. For an illustrative 16 MiB buffer drained in full 16 KiB writes with no new arrivals, prefix erasure alone shifts 8581545984 bytes, approximately 7.99 GiB. This is deterministic byte accounting, not a measured network benchmark. Larger queued buffers and short writes make this a more important candidate than cosmetic moves of small objects.

The following `shrink_to_fit` also requests reallocation whenever capacity exceeds twice the remaining size, including a request to release capacity whenever the queue empties. Its allocator and memory-retention tradeoff needs measurement; simply deleting it changes retention behavior. `PipeSource` already provides a parallel framework example that advances `writeOffset` and compacts at a later enqueue boundary rather than after each write.

The invariant is one authoritative unsent suffix with correct byte accounting, bounded handler work, backpressure, drain notifications, error handling, and graceful plain/TLS shutdown. An offset or representation change affects queue-size consumers and possibly public class layout/ABI; it needs design and approval before implementation. Do not hide the shifting cost by unbounding write work or silently increasing limits. Relevant existing coverage is `SocketWriterResourcePolicyTest.cpp` plus the stream-shutdown tests.

## MQTT ownership and traversal

### Broker Message has copying but no moving special members

- [x] Evaluate actual ownership transfer in [`Message.h`](../../src/iot/mqtt/server/broker/Message.h#L54) and [`RetainTree.cpp`](../../src/iot/mqtt/server/broker/RetainTree.cpp#L138).

`Message` explicitly declares copy construction and copy assignment, suppressing implicit move operations. Constructing it from `std::move(source)` currently copies its strings; the probe confirmed three allocations including a complete 1 MiB payload copy. By contrast, the existing explicit move of MQTT `types::String` allocated nothing. Merely adding more `std::move` expressions to `Message` consumers would not remove this copy.

`RetainTree::retain(Message&&)` accepts an owned temporary but passes it through a const-reference path into a retained leaf assignment, copying the final payload. Effective move operations and a consuming handoff at that final unique-owner boundary are both required to realize a saving. Subscription fan-out and offline session queues still need independent retained state for each consumer; moving into the first recipient would be incorrect. Review all special members and moved-from use, serialization, retained replacement, offline queueing, QoS handling, and reconnect persistence. Net production-code growth requires approval.

### Topic recursion repeatedly copies an owned suffix

- [x] Review recursive handoffs in [`RetainTree.cpp`](../../src/iot/mqtt/server/broker/RetainTree.cpp#L138) and [`SubscriptionTree.cpp`](../../src/iot/mqtt/server/broker/SubscriptionTree.cpp#L187).

Traversal accepts `std::string topic` by value, erases its prefix, then passes the remaining local suffix as an lvalue into another by-value recursion. A single-child retain traversal has a terminal owned suffix that can transfer without another clone. Subscription traversal can follow both an exact and a `+` branch, so its first branch must preserve the suffix for the second; moving indiscriminately would change wildcard delivery. Restrict changes to demonstrated final uses, or separately evaluate a borrowed traversal representation whose owner survives the complete synchronous recursion. Validate exact, `+`, `#`, overlapping subscriptions, retained replay, and deep topics. Prefix erasure remains a separate byte-shifting cost even if a recursive copy becomes a move.

## Other confirmed or conditional opportunities

### MCP read-only JSON snapshots

- [x] Review local snapshots in [`client/Mcp.cpp`](../../src/mcp/client/Mcp.cpp#L1143), [`Headers.cpp`](../../src/mcp/Headers.cpp#L67), [`Decode.cpp`](../../src/mcp/Decode.cpp#L186), and the corresponding server progress/input validation paths.

The client copies `notification.params` through `value_or`, then copies metadata and selected subtrees while validating and dispatching notifications. Header-schema annotation and prompt-role validation also copy JSON values that are only inspected. Avoiding complete read-only subtrees offers a real saving when those values own strings, arrays, or objects. Borrowing can preserve the input's existing synchronous lifetime; locally retained callback data must still own its values. Small numeric IDs and enum-like values do not justify a performance claim merely because a checker proposes a reference. Verify reentrancy, state-map erasure during callbacks, and every value retained after return before changing these sites.

### MCP registration definitions are copied before serialization

- [x] Review the four nullable-handler registration paths in [`server/Server.cpp`](../../src/mcp/server/Server.cpp#L1703).

The conditional `handler ? handler->getDefinition() : Definition{}` produces an owned definition snapshot, including JSON schemas and metadata, before the registration description is constructed. In the tool path, the snapshot is const, so `std::move(definition.annotations)` also copies. A reference declaration alone does not avoid the conditional's value conversion. Preserve null-handler rejection and immutable registered definitions while removing the redundant snapshot where possible. This is registration/startup work, not evidence of a message-processing bottleneck; no schema-mutation or public API change is authorized by this audit.

### Header and query locals are copied at their final insertion

- [x] Review [`Fields.cpp`](../../src/web/http/decoder/Fields.cpp#L157) and [`RequestParser.cpp`](../../src/web/http/server/RequestParser.cpp#L106).

The parser owns newly produced header-name/value strings, then copies them into `fields.emplace`. Query parsing similarly declares owned decoded key/value strings const and copies them into `insert_or_assign`. Their selected insertion branches have no later use of the local strings. Moving eligible locals into the owning maps can remove heap-buffer duplication for longer values; short-string moves may still copy inline bytes and must not be advertised as universally faster. Preserve duplicate-header joining, case-insensitive lookup, last-query-value-wins behavior, and error messages.

### Completed output streams copy their buffer

- [x] Extend the existing [logging stream-finalization issue](../logging/performance-analysis.md#copy-of-the-message-buffer-during-stream-finalization) to the public stream wrapper and other proven terminal extractions.

`snode::log::Stream::flush` also calls the lvalue `state->buffer.str()` after marking the stream emitted. Similar local final-return extractions occur in core connection/context formatting, HTTP diagnostic formatting, configuration/CLI formatting, and tool JSON writing. C++20's rvalue `str()` can transfer an owned completed buffer. The candidate inventory contains 41 extraction sites; these are not 41 interchangeable edits. Some formatter calls inspect a buffer and then continue using it, and regex-match `.str()` is a different API. Move only at a proven final use; preserve snapshots or use a non-owning inspection where appropriate. The existing logging note remains the authority for its previously recorded finalization finding.

### Disabled public streams allocate state

- [x] Avoid constructing unused state in [`Log.cpp`](../../src/log/Log.cpp#L132), including its parallel `systemError` path.

The public wrapper calculates `isEnabled` but unconditionally allocates `Stream::State`, including an output stream, before the enabled-only emitter setup. The disabled-debug public-boundary probe observed one 416-byte allocation with logging off. `Stream` already handles a null state in insertion and flushing, so the existing disabled representation can be used without creating a second logger path or changing the public API. Validate no formatting or emission, zero state allocation for disabled levels, moves of disabled streams, and exactly-once enabled flushing. This allocation finding is distinct from record encoding and queueing.

### Owned MCP request options are copied through wrappers

- [x] Evaluate terminal forwarding in [`client/Mcp.cpp`](../../src/mcp/client/Mcp.cpp#L509) and its `callTool`, `readResource`, and `getPrompt` wrappers.

These methods receive owned by-value `RequestOptions`, then pass the locals onward as lvalues into another by-value owner. A string-valued `progressToken` can be cloned twice along `callTool -> request -> Operation` even though each local is finished. Moving those owned locals can avoid string-buffer copies. Numeric-token and empty-token cases have no comparable payload saving, so the recommendation is conditional on the active alternative and token length. Keep timeout, task, and progress-token semantics unchanged; the existing borrowed method-name arguments are not implicated.

## Suggestions rejected or deliberately constrained

| Site or suggestion | Ownership conclusion |
| --- | --- |
| Add `std::move` to existing HTTP client/server forwarding wrappers | Their baseline `std::forward` already preserves the rvalue category. Additional spelling alone does not remove a copy. The separately approved consuming factory overloads are now applied and covered by callback copy/lifetime tests. |
| Change `SocketConnectionT::activate`'s failure callback to a reference | The callback must survive `delete this` and can be retained for deferred failure reporting. A borrowed replacement is unsafe without a different lifetime proof. |
| Move Express request headers from the original HTTP request | Headers remain needed by the original request's transport/upgrade behavior. The source explicitly preserves them; body and other eligible fields already move. |
| Flag `return std::move(content)` or `return std::move(fields)` | These return references to members for extraction; they are not local NRVO candidates. The moves are intentional. |
| Remove const from every destination initialized by `std::move` | A const destination does not prevent its initial move from a mutable source. Completed JSON-RPC framing strings and task shutdown snapshots are examples. |
| Treat `MasterRequest`'s base-subobject move as moving the entire derived object | Remaining derived fields are transferred afterward and the source is deliberately reinitialized. The checker warnings alone do not prove unsafe reuse or extra copying. |
| Move MQTT fan-out payload into every subscriber | Multiple subscribers and offline sessions require independent retained ownership. Only a proven final unique-owner handoff can consume the source. |
| Replace callback copies in timers, next-tick events, SQL commands, or queued request commands with references | Those objects outlive the registering stack frame. Their retained callbacks/data need ownership; an API overload accepting ownership would be a separate design. |
| Flag MariaDB's temporary `LogScopeOwner` parameter as an entry copy | The delegating caller produces a temporary, so the parameter can be constructed directly. The three receiver scopes need their own lifetimes; changing the parameter spelling does not eliminate their ownership work. |
| Move `std::error_code`, small role optionals, numeric IDs, pointers, or string views | These do not transfer a heap buffer. No performance finding follows merely from adding or removing `std::move`. |
| Move borrowed packet/JSON getters simply because they are passed by const reference | Serialized MQTT fields use a different byte representation and JSON events may be retained. Changing call-site value category alone does not remove conversion or required ownership. |

MariaDB command sequences already move into their owning queue, Unix physical sockets explicitly transfer descriptor/path ownership, and buffered HTTP request/response delivery already moves completed bodies and header containers at its later handoff. No broad replacement of these established ownership paths is recommended.

## Verification and next action

The first implementation candidates are the completed HTTP body handoff, the two-part attribute ownership repair, iterator-range JSON parsing, and read-only JSON-RPC error validation. They remove whole allocations/copies while preserving the current architecture. The existing logging copy/encoding findings remain open in their [separate analysis](../logging/performance-analysis.md).

Before each fix, record the affected public outcomes and a representative baseline. Verify allocation/copy counts and complete-path throughput/latency on an identifiable optimized build, including populated/changing state and reentrant callbacks where relevant. Preserve names, wire formats, defaults, limits, logging requirements, and shutdown behavior. An operation-count reduction or a faster isolated helper is not proof of an application speedup. Any net production-code growth, public ABI change, queue-architecture extension, or unagreed behavior change requires the owner's approval before implementation.

Production lines changed by this audit: 0. Repository test lines changed: 0. The unrelated HTTP client-header edit is not owned by this task and is excluded from that accounting. Only analysis documentation and diagnostic artifacts were created or updated.

## Evidence and temporary paths

Preserved local evidence: `local/docs/performance/copy-ownership-audit-2026-12-04/`, excluded from Git by the existing `/local/` rule. It contains the source inventory, exact analysis configuration, per-file check results and logs, diagnostic list, source positions/hashes, probe source and output, provenance, and the unrelated-source-change patch. The copied evidence and this self-contained note remain available after temporary cleanup.

The canonical checkout is `/home/voc/projects/snodec/snode.c`. The analysis used `/tmp/codex/build/snode.c/copy-ownership-audit-H3qpGX/` for its fresh CMake configuration and diagnostic executable, and `/tmp/codex/artifacts/snode.c/copy-ownership-audit-H3qpGX/` for raw evidence. No additional checkout, installation, commit, push, or publication was performed. These temporary directories can be removed after the preserved evidence is reviewed. The repository's clang-tidy baseline matches the canonical local baseline; pre-existing differences in `.clang-format` and two formatting modules were recorded without editing them during this analysis-only task.
