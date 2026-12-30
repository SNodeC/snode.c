# MCP application and protocol regressions

`BUILD_PACKAGING_TESTS` selects functional checks such as `McpDevelopmentFunctionalTest` for the assistant's stdio and HTTP operations on an isolated header tree. `McpSchemaTest` exercises runtime schemas. Enable `BUILD_DEVELOPMENT_TESTS` for the separate source check in `McpSchemaFormattingTest`, preview compilation and cancellation timing in `McpDevelopmentTest`, source searches, replay expiry and the optional SDK regressions. Use both switches for the full suite.

`McpReadTest` checks exact source-header byte ranges over stdio and HTTP, including the complete structured result and its serialized text mirror. `McpReadSdkTest` repeats the declaration read through the official TypeScript SDK on both transports.

To enable the SDK test, install `@modelcontextprotocol/client@2.4.0` in an external test dependency directory and configure `SNODEC_MCP_SDK_ROOT` with the package directory containing `package.json` and `dist/`. Node.js must be available. The server and normal build do not depend on this test package.

`McpSourceSearch_stdio` and `McpSourceSearch_http` search the source header tree with explicit eight-second budgets per search. Both exercise an open subscription and an independent read answered within 750 ms while the search remains active. `TimerEqualDeadlineTest` controls the existing clock boundary in its test executable to give distinct timers identical deadlines, then checks restart and cancellation without changing the production clock.

`McpShowcaseTour_*` drives SNode.C's public C++ client against the separate snodec-mcp-showcase executables in both protocol eras over stdio, HTTP and HTTPS; `McpShowcaseWire_*` independently checks raw envelopes. Only the two SDK stdio showcase tests are disabled by owner decision because SDK 2.4.0 drops the final progress callback when the result arrives in the same batch. Their exact assertions remain unchanged; SDK HTTP, read and client tests remain enabled when configured.

`McpHttpReplayTest` and `McpTlsReplayTest` disconnect a legacy GET SSE channel, delete its session, wait through the router cleanup interval, reject reuse of the deleted session, verify a fresh request and require clean server shutdown. They also retain the existing replay, eviction, expiry, isolation and no-duplicate-execution checks.

`McpDevelopmentInventory_*` guards both development-assistant transports and protocol eras against the exact `69b16419a` inventories: four tools, two resources, one prompt and one resource template, each on one page. It also rejects showcase registrations, synthetic HTTP routes and synthetic CLI policy options. Showcase tours, raw-wire tests, SDK tests and independent HTTP/HTTPS policy checks target `snodec-mcp-showcase-stdio` and `snodec-mcp-showcase-http`. The reusable router fixture regressions remain independent library controls.

`McpReplyTypeTest` is a regular C++20 unit test. Its compile-time assertions check that the three matching reply/result pairs are accepted and all six mismatches are rejected. The development build compiles the checks, and CTest runs the resulting executable.

The showcase now includes `sampling` and `roots` (37 tools total). Every typed tour answers sampling with a deterministic model and roots with an informational `file:///showcase/workspace` URI; no model provider or filesystem access is performed. Raw-wire cases independently check the sampling text/tool-use and roots envelopes, including result metadata, over both protocol eras and all three transports. `McpClientInputsTest` covers mixed elicitation/sampling/roots rounds, independent asynchronous replies, missing capabilities, application refusal, exceptions, abandonment, deadlines, cancellation and disconnect. Native-client sampling and roots remain unqualified.

The completion scenarios add sampling image/audio, context and model options, a complete tool-use/tool-result round trip, client-hosted legacy sampling/elicitation tasks, bidirectional legacy ping, URL completion and the URL-required error. The modern logging cases opt in through request metadata and assert stream delivery; missing opt-in and invalid levels are separate controls. Client task TTL, waiting result ownership, cancellation and session isolation are checked in `McpClientInputsTest`. The two SDK stdio showcase tests remain owner-disabled; this work requires no SDK installation or modification.

### Rechecking SDK stdio progress

Run the two registered commands directly from the CTest JSON inventory, including the tasks dependency. With Node 24.24.0, client 2.4.0 and 2.5.0 and tasks 0.2.3, both eras delivered three ordered notifications to the transport observer with the original progress token before the correlated response. Both clients reported an unknown token for step three and called the handler twice. The SDK schedules notification dispatch through a promise and deletes the handler synchronously when it sees the response. A single pipe read can contain both frames.

Re-enable both cases when the unmodified SDK delivers all three callbacks even for coalesced frames. Keep the wire and callback assertions and avoid delays between the last notification and the result.
