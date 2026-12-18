# SNode.C v6.0.0

## Compatibility

- TLS clients and servers refuse TLS 1.2 renegotiation. Peers that accept the refusal can continue exchanging data on the existing connection. Peers that require a new handshake must open a new connection. TLS 1.3 post-handshake messages remain supported by the reader.

This release requires source changes for custom MQTT transports and derived packet code. Recompile and link consumers against framework SONAME `.so.6.0`. Custom MQTT transports must report admission and derived code must leave packet identifier ownership to MQTT. Update CMake package lookups to require SNode.C 6.0.0; later 6.x releases remain eligible.

All five MCP libraries now use the independent SONAME `.so.9`. The server protocol constructor and internal dispatch signatures changed. Rebuild the HTTP bindings and consumers together. Their VERSION follows the framework release, 6.0.0.

## MQTT 3.1.1 conformance

- MQTT contexts own their protocol instance and cannot be copied. A default-constructed submission reports `Rejected` until assigned a send result.
- CONNECT now reports the clean-session flag, reflection and protocol level consistently for constructed and received packets. The bridge bit stays on the wire. Derived packet code should use the getters in place of the removed protected `cleanSession` and `reflect` fields.
- Common packet and wire type definitions now belong to `snodec::mqtt`. Both roles and WebSocket adapters use the same packet implementation. Link the common target directly when using its packet classes without a role. Upgrade the libraries together and rebuild MQTT consumers.

- Rebuild MQTT consumers. `sendPublish`, `sendSubscribe` and `sendUnsubscribe` now return `Mqtt::Submission`. See [submission semantics](docs/guides/mqtt-submission.md). Custom MQTT contexts must return local admission from `bool send(const char*, std::size_t)`. The protected identifier generator is internal now.
- A new virtual `onConnackRejected` callback reports negative broker return codes. The success callback remains acceptance-only. Both MQTT components now install the base headers required by their packet decoders.
- `iot::mqtt::matchTopic(topic, filter)` applies the broker’s MQTT wildcard rules to one name and one filter. Malformed strings and invalid filters never match.
- Client and server PUBLISH decoding now preserves binary payloads beyond 65,535 bytes and checks the topic and packet identifier against the declared Remaining Length.
- Session and broker JSON stores preserve non-UTF-8 payloads using a Base64 object in the `message` field. Existing string records still load. Upgrade readers before saving binary payloads.
- Topic matching now preserves empty levels. Older subscription stores recorded `sport/` and `sport` as the same filter. Clients that need the trailing empty level must resubscribe to `sport/` after upgrading.
- The session store now writes pending PUBREL packets under `pubrel_map`, including their replay order. Existing stores using `pubrel_packetidentifier_set` still load in their recorded order.

## MCP

- Oversized results produce a correlated error when it fits the output frame. The original result remains rejected, so applications can retain undelivered data. Frame limits and queued output pressure are checked separately for stdio, HTTP and replayed SSE.

- `Server::onNotificationChannel` supplies an eligible legacy sender after initialization without requiring a tool call. A replacement HTTP GET gets a new sender. Use `setExtensionAccess` to check live grants on every extension send.
- Register exact methods with `Server::extension(mcp::Extension, Json)` and pass the contract list to `setExtensionNotificationHandler`. Legacy server-only notification contracts require explicit selection. HTTP sessions retire when the same credential is reauthenticated with different claims or rejected with 401.

- Applications can [declare extension settings](docs/mcp/README.md#application-extensions), send negotiated notifications from a request context and receive them through the client extension handler. The 2025 binding uses the initialized channel and skips GET replay when an experimental extension is negotiated. The 2026 binding requires a live ordinary request.
- An optional [resource access predicate](docs/mcp/README.md#resource-access) controls discovery, reads, subscription admission and each update. It disables resource list change notifications and legacy replay for GET streams and streamed resource reads. Without a predicate, resources remain shared. HTTP sessions now also require matching principal identity and claims.

## Core, HTTP and configuration

- Stream disconnect callbacks can inspect the first terminal error, including TLS failures and invalid JSON-RPC framing.
- Aborted HTTP requests cancel their deferred JSON operations.
- Configuration and command-line output preserve argument boundaries, including quoted stdio commands.
- The Base64 alphabet remains available during static destruction.

# SNode.C v5.0.1

Move-assigning a timer detaches the previous receiver before attaching its replacement. A handle can now cancel the replacement after the event loop destroys the old receiver. Existing binaries can use this patch without recompiling or relinking. [#366](https://github.com/SNodeC/snode.c/pull/366)

# SNode.C v5.0.0

Breaking: completion callbacks are never invoked before the call returns. Rebuild consumers against framework SONAME `.so.5.0` and MCP SONAME `.so.8`. Update CMake package lookups that request version 4 to version 5.

- Open files with `FileReader::open(path, flags)` and inspect the returned pointer and `errno`. The callback overload has been removed. Use `Pipe::create()` to obtain either `Pipe::Endpoints` (source, sink) or an error number.
- HTTP client file and upgrade initiation notifications and HTTP server and Express `sendFile` / `download` status notifications run later. Capture values or guard objects used by these callbacks.
- Server and Express `upgrade` send the 101 response before switching protocols and send the selected error response on failure. The status callback reports the selected protocol or an empty string. Remove `res->end()` and `sendStatus()` from it.
- MCP client submission errors, including unsupported revision-specific commands and HTTP transport rejection, arrive after the call returns. MCP client and server late cancellation observers and stdio late completion observers receive the recorded event asynchronously once per registration. Previously registered observers can still run during cancellation or teardown.
- A queued stdio attachment that reaches shutdown before starting receives no status callback. The caller retains its descriptors.
- Both `core::EventReceiver::atNextTick` overloads default to `DuringStopping::Drop`. They check for STOPPING at submission and delivery. Pass `core::EventReceiver::DuringStopping::Run` for work that must execute as the loop drains. The weak-owner overload also requires a live owner with either policy.
- Forward `resolve` and the Local/Remote configuration callbacks deliver an ordered vector of socket addresses. Take `front()` on success where one address suffices, or iterate the vector in place of `useNext()`. Reverse resolution still delivers one address.
- Public TLS handshake and shutdown helpers deliver immediate outcomes on the next tick. The borrowed SSL object must remain alive through completion.

# SNode.C v4.2.2

## Fixes

- Test-only fix for Debian armhf and riscv64 builds under QEMU user emulation. When seccomp fault injection is unavailable, `StdioLaunch-observer-failure` skips before starting its child. On systems with seccomp support, it still verifies that the launcher kills and reaps the child after `pidfd_open()` fails with `EMFILE`. [#360](https://github.com/SNodeC/snode.c/pull/360)

# SNode.C v4.2.1

## Fixes

- Build with GCC 12 (Debian bookworm): IPv6 scope formatting no longer triggers `-Werror=restrict`. [#358](https://github.com/SNodeC/snode.c/pull/358)

# SNode.C v4.2.0

## Upgrading from v4.1.1

This release requires no direct change to application source. Relink applications against the framework libraries with SONAME `.so.4.2`.

- **Configuration.** `--reverse-lookup` replaces `--numeric-reverse` with the meaning inverted. The default is off. Remove `numeric-reverse=true` to keep numeric addresses. To keep resolving host names, including where you relied on the previous default, set `reverse-lookup=true` or pass `--reverse-lookup` in the relevant local or remote section. [#345](https://github.com/SNodeC/snode.c/pull/345)
- **DNS.** IPv4 and IPv6 forward and reverse lookups now run asynchronously through c-ares. The event loop continues serving other connections while DNS is pending. Building and running the IP transports requires c-ares 1.18.1 or later (Debian build package `libc-ares-dev`). The GNU flags `AI_IDN` and `AI_CANONIDN` have no effect. Pass internationalized host names in ASCII (Punycode) form. [#350](https://github.com/SNodeC/snode.c/pull/350)
- **HTTP clients.** `http::Client` accepts an optional socket-context-factory type and factory arguments. Existing client declarations remain source-compatible. [#351](https://github.com/SNodeC/snode.c/pull/351)
- **Diagnostics:** the event loop logs a warning when the work of a single tick blocks it for more than 1 s, naming the slowest event. [#354](https://github.com/SNodeC/snode.c/pull/354)

## Fixes

- Bluetooth L2CAP/RFCOMM address formatting no longer overflows its buffer. [#355](https://github.com/SNodeC/snode.c/pull/355)
- Express routing no longer accesses a disconnected socket context when middleware calls `next()`, preventing a segfault. [1aee7ac](https://github.com/SNodeC/snode.c/commit/1aee7ac54b167e1e0590e381c0ce01127d00ac21) · [#353](https://github.com/SNodeC/snode.c/pull/353)
- Descriptor event receivers stop receiving queued events once disabled. TLS fatal errors and clean `close_notify` no longer cause double disable or resume while disabled. A shadowed receiver can suspend or resume without changing the front receiver's multiplexer entry. [1963872](https://github.com/SNodeC/snode.c/commit/196387221244d15d33c1ce3e1cad47a1bac09253) · [#352](https://github.com/SNodeC/snode.c/pull/352)
- The MCP cancellation test keeps callback state alive through server destruction. The input-window test exercises its deadlines with a controlled clock. [#348](https://github.com/SNodeC/snode.c/pull/348)

## Internal interfaces and ABI

For code that configures lookup directly, `setNumericReverse(value)` becomes `setReverseLookup(!value)`. `SocketAddress::init()` becomes `resolve(callback)`. The `SocketAddress(sockAddr, len)` constructor creates a numeric endpoint. Its former `numeric` argument moves to the static `resolve(sockAddr, len, reverseLookup, callback)` with inverted meaning. Config's `getSocketAddress()` reads an address by value, and `getSocketAddress(callback)` resolves it. Stream connection constructors take both resolved addresses. IPv6 uses the IPv4 resolver in place of `net::in6::SocketAddrInfo`. `resolve()` now always calls back asynchronously, for every address family, forward and reverse. [#345](https://github.com/SNodeC/snode.c/pull/345) · [#350](https://github.com/SNodeC/snode.c/pull/350)

The independent MCP SOVERSION increases from 6 to 7 for `libsnodec-mcp`, `libsnodec-mcp-client`, `libsnodec-mcp-client-http`, `libsnodec-mcp-server`, and `libsnodec-mcp-server-http`. The HTTP client factory type changes exported template symbols in `libsnodec-mcp-client-http`. All five libraries share the version. Relink applications that use them against `.so.7`.
