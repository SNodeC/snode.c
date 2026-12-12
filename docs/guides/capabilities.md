<a id="banner"></a>

<!-- snodec:begin page-header -->
<a id="banner"></a><a id="page-overview"></a>
<p><picture><source media="(max-width: 640px)" srcset="../media/nav/banner-guides-compact.svg"><img src="../media/nav/banner-guides.svg" alt="SNode.C — Guides" width="100%"></picture></p>
<p><a href="README.md#banner" title="Up to Guides"><picture><source media="(prefers-color-scheme: dark)" srcset="../media/nav/up-guides-dark.svg"><img src="../media/nav/up-guides-light.svg" alt="Up to Guides" title="Up to Guides" width="160" height="28"></picture></a><a href="https://github.com/VolkerChristian#banner" title="Volker Christian account"><picture><source media="(max-width: 640px) and (prefers-color-scheme: dark)" srcset="../media/nav/account-icon-dark.svg"><source media="(max-width: 640px)" srcset="../media/nav/account-icon-light.svg"><source media="(prefers-color-scheme: dark)" srcset="../media/nav/account-dark.svg"><img align="right" src="../media/nav/account-light.svg" alt="Volker Christian account" title="Volker Christian account"></picture></a><a href="https://github.com/SNodeC#banner" title="SNode.C organization"><picture><source media="(max-width: 640px) and (prefers-color-scheme: dark)" srcset="../media/nav/organization-icon-dark.svg"><source media="(max-width: 640px)" srcset="../media/nav/organization-icon-light.svg"><source media="(prefers-color-scheme: dark)" srcset="../media/nav/organization-dark.svg"><img align="right" src="../media/nav/organization-light.svg" alt="SNode.C organization" title="SNode.C organization"></picture></a><a href="../../README.md#banner" title="SNode.C repository"><picture><source media="(max-width: 640px) and (prefers-color-scheme: dark)" srcset="../media/nav/repository-icon-dark.svg"><source media="(max-width: 640px)" srcset="../media/nav/repository-icon-light.svg"><source media="(prefers-color-scheme: dark)" srcset="../media/nav/repository-dark.svg"><img align="right" src="../media/nav/repository-light.svg" alt="SNode.C repository" title="SNode.C repository"></picture></a><br clear="all"></p>
<!-- snodec:end page-header -->

# SNode.C capability map

This inventory describes the public framework’s major capability families. Optional dependencies and target-specific package selections determine which components are installed. The [API reference](https://snodec.github.io/snode.c-doc/html/namespacecore.html) opens the core namespace of the legacy snapshot; follow its classes or the namespace index for other framework modules. This snapshot is not a versioned reference for the current checkout.

## Runtime and composition

- **Event-driven execution.** A shared event loop dispatches readiness, timers and lifecycle callbacks. Applications can combine multiple clients and servers.
- **Multiplexers.** `select`, `poll` and Linux `epoll` implementations.
- **Timers and deferred work.** One-shot/repeating timer and event facilities integrate application work into the runtime.
- **Client/server lifecycle.** Connect and listen operations, state callbacks, retries and client reconnection.
- **Flow control.** Each connect/listen activation has its own control handle. Keep the handle if you need to control that activation; discarding it does not stop the operation.
- **Shutdown.** Signal-aware termination and connection shutdown support.
- **Streams and piping.** Buffered reads/writes, pipe/source/sink facilities and configurable write-queue limits and watermarks.
- **Protocol extension.** A `SocketContextFactory` creates each connection’s `SocketContext`; a context implements application-protocol behavior.

SNode.C does not make a blocking callback asynchronous. Keep CPU-intensive or blocking application work away from the event-loop path and respect object lifetimes when integrating external workers.

## Connection variants

The stream families provide client and server templates. `legacy` means **plain/unencrypted**; `tls` selects the TLS connection layer.

| Family | Namespace | Endpoint |
| --- | --- | --- |
| IPv4 | `net::in` | Host + port |
| IPv6 | `net::in6` | Host + port |
| Unix domain | `net::un` | Socket path |
| RFCOMM | `net::rc` | Bluetooth address + channel |
| L2CAP | `net::l2` | Bluetooth address + PSM |

Append `stream::legacy` or `stream::tls` to the namespace. Both Bluetooth families require BlueZ.

For example, a custom context factory can be used with `net::in::stream::legacy::SocketServer<MyFactory>` or `net::in::stream::tls::SocketServer<MyFactory>`. Changing the connection type does not replace the protocol implementation; certificates, trust and peer verification must still be configured for TLS.

`net::un::dgram::Socket` is a separate lower-level facility. This inventory covers the stream framework, not UDP, DTLS, QUIC or HTTP/3.

## HTTP and Express-style applications

- HTTP client and server APIs, including request and response headers, bodies and streaming.
- HTTP upgrades, used by WebSockets and custom upgrade implementations.
- Express-style route registration, composed routers and route parameters/regular-expression matching.
- Middleware for static resources, JSON bodies, HTTP Basic authentication, virtual hosts and request logging.
- Plain and TLS convenience wrappers; IP, Unix and RFCOMM wrappers are present where defined by the relevant module.
- File/body delivery and application-level control over buffering and resource limits.

HTTP/1.x is the intended scope of these APIs. Express-style naming does not imply drop-in compatibility with JavaScript Express or the Node.js package ecosystem.

## WebSockets

Client and server implementations handle HTTP upgrade, WebSocket framing and application subprotocols. Applications implement the subprotocol behavior separately from socket transport. The source includes echo subprotocol examples and MQTT-over-WebSocket adapters.

Plain WebSockets and TLS-protected WebSockets use the corresponding HTTP connection. A WebSocket connection is bidirectional; SSE is not a substitute when both sides must send application messages over the same stream.

The [complete WebSocket example](examples.md#talk-both-ways-with-a-websocket) includes the HTTP upgrade route, browser client, build file and run instructions.

## Server-Sent Events

On the server, stream `text/event-stream` responses with SSE fields and message boundaries. On the client, `EventSource` provides open/error callbacks, ordinary message callbacks, named event listeners and reconnect behavior. Event IDs and the `Last-Event-ID` mechanism support resumption, but **the application must implement any event retention and replay policy**; reconnecting does not create a durable event log.

Use SSE for telemetry, progress and live status flowing from server to client. The [inline server and native client](examples.md#receive-a-server-sent-event) demonstrate named-event delivery.

## MQTT

The framework contains **MQTT 3.1.1** packet handling, client/server APIs, broker facilities and MQTT-over-WebSocket adapters. MQTT QoS, sessions, subscriptions, retained messages and will messages belong to this protocol layer. Applications choose their authentication, authorization, persistence and resource policies.

See [MQTT submissions and acknowledgement correlation](mqtt-submission.md) for installed targets, identifier lifetime, broker rejection and topic matching.

SNode.C is the library foundation; [MQTTSuite](https://github.com/SNodeC/mqttsuite#banner) supplies the broker, bridge, integrator, CLI and database-store executables. Neither this inventory nor MQTT 3.1.1 support implies MQTT 5 support.

## Data, configuration and operations

- **MariaDB connector.** Event-driven database access through the optional `db-mariadb` component.
- **C++ / CLI / configuration files.** Configure application sections and named instances through the same configuration model.
- **`snodec-control`.** Discover an application’s configuration, inspect/edit values, generate configuration files and optionally use a Curses terminal UI.
- **Retry and reconnect policy.** Retry limits, delays, backoff and jitter; reconnect after connection loss.
- **Timeouts and limits.** Connection timeouts, write queues and protocol/body limits; see the [resource-policy reference](../design/resource-policies-and-streaming.md#banner).
- **Semantic logging.** Text/JSON output; application/framework, component, boundary and instance filtering; structured context and hex dumps.
- **CMake components.** Imported `snodec::…` targets for external applications.
- **Packaging.** [Binary packages](https://github.com/SNodeC/Packages#banner) and [source builds](build-from-source.md#banner).

## Demonstrations and deployment

The source contains HTTP, echo, WebSocket, database and OAuth2 demonstrations. Production services still need explicit access controls, TLS configuration and qualification on their target hardware; the OAuth2 sample is a learning application.

Next: [build from source](build-from-source.md#banner), [run the examples](examples.md#banner) or [deploy](deployment.md#banner).
