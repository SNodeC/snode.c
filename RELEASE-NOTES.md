# SNode.C v5.0.0

## Upgrading from v4.1.1

IPv4 and IPv6 connections report numeric local and remote addresses by default. Remove a bare `--numeric-reverse` or `--numeric-reverse=true` to keep numeric output. To retain the old default of looking up names, or to replace `--numeric-reverse=false`, use `--reverse-lookup` or `--reverse-lookup=true` in the desired client or server `local` or `remote` section. In C++, replace `setNumericReverse(value)` with `setReverseLookup(!value)` and invert checks of `getNumericReverse()` when switching to `getReverseLookup()`. CMake replaces `IN_NUMERIC_REVERSE` and `IN6_NUMERIC_REVERSE` with `IN_REVERSE_LOOKUP` and `IN6_REVERSE_LOOKUP`. The corresponding OpenWrt options are `SNODEC_IPV4_REVERSE_LOOKUP` and `SNODEC_IPV6_REVERSE_LOOKUP`. All default to off. [#345](https://github.com/SNodeC/snode.c/pull/345)

Building the IP transports now requires c-ares 1.18.1 or later. Forward and reverse DNS run on the event loop asynchronously. A connect or listen callback can arrive after a DNS answer. When reverse lookup is enabled, that connection waits for its own local and remote results. A failed PTR lookup yields the numeric endpoint, and the event loop continues serving other connections. [#350](https://github.com/SNodeC/snode.c/pull/350)

### Address API changes

Rebuild consumers against this version. Applications that resolve addresses directly or construct stream connections need the following source changes. [#350](https://github.com/SNodeC/snode.c/pull/350)

- Replace `address.init()` with `address.resolve(callback)`. For IP addresses with explicit hints, replace `address.init(hints)` with `address.resolve(callback, hints)`. Use the callback's `const SocketAddress&` and `const core::socket::State&` for the result and error handling. Numeric IP addresses and non-IP transports complete inline. DNS results arrive on a later tick. A direct address lookup owns a copy and can deliver after the original address is destroyed. Each resolved address copy advances independently through its candidates with `useNext()`.
- Replace `SocketAddress(sockAddr, len, numeric)` with `SocketAddress(sockAddr, len)` to construct a numeric IP endpoint. Use the static `SocketAddress::resolve(sockAddr, len, reverseLookup, callback)` for configurable reverse lookup.
- Config `getSocketAddress()` is a read-only accessor that returns a value. Before resolution it returns the configured address. Use `getSocketAddress(callback)` to resolve it. The first successful result is cached until `renew()`.
- Pass the resolved local and remote addresses when constructing a stream `SocketConnection`.
- IPv4 and IPv6 now share the resolver. The separate `net::in6::SocketAddrInfo` type and header were removed. Code using the old synchronous `net::in::SocketAddrInfo` interface should use the address callback API.

The c-ares resolver uses hosts-file and DNS lookups. The first lookup after an idle period reloads resolver configuration. Names supplied exclusively by a libc NSS module may no longer resolve. The GNU flags `AI_IDN` and `AI_CANONIDN` remain accepted by `setAiFlags` and have no effect. Pass internationalized names in ASCII (Punycode) form.

- `web::http::client::Client` accepts an optional socket-context factory template parameter and forwards extra arguments to the factory constructor. Existing HTTP client code compiles unchanged with the default factory.

## Fixes

- Disabling a descriptor event receiver now suppresses delivery of events already queued for it in the same tick. [#345](https://github.com/SNodeC/snode.c/pull/345)
- Express stops dispatch when middleware calls `next()` after the client disconnects. This prevents a crash while accessing the disconnected socket context. [1aee7ac54](https://github.com/SNodeC/snode.c/commit/1aee7ac54b167e1e0590e381c0ce01127d00ac21)
- The MCP cancellation contract now documents that server destruction synchronously invokes pending task cancellation callbacks. Captured state must remain valid through that call. The test counter now outlives the server, and the MCP input-window test exercises its deadlines with a controlled clock. [#348](https://github.com/SNodeC/snode.c/pull/348)
