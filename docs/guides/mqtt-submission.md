# MQTT 3.1.1 submissions

Use the installed client component in a C++20 target.

~~~cmake
find_package(snodec CONFIG REQUIRED COMPONENTS mqtt-client)
target_link_libraries(my-client PRIVATE snodec::mqtt-client)
~~~

Include `<iot/mqtt/client/Mqtt.h>` and `<iot/mqtt/Topic.h>`. Include the corresponding header under `iot/mqtt/packets/`, such as `<iot/mqtt/packets/Pubcomp.h>`, to inspect a callback packet. For the server role, use the `mqtt-server` component and `snodec::mqtt-server`. The two roles share `snodec::mqtt`.

After the session is established, inspect the result of a send in a client subclass on the event loop. Here `pending` is the application's correlation table and `bytes` is a `std::string` that may contain arbitrary bytes.

~~~cpp
const auto sent = sendPublish("room/value", bytes, 2, false);
if (sent.status == Submission::Status::Pending) {
    pending.emplace(sent.packetIdentifier, "room/value");
}
~~~

~~~cpp
void onPubcomp(const iot::mqtt::packets::Pubcomp& packet) override {
    pending.erase(packet.getPacketIdentifier());
}
~~~

`Submitted` means QoS 0 was handed off without an identifier. `Pending` carries the identifier to match in `onPuback` (QoS 1), `onPubcomp` (QoS 2), `onSuback` or `onUnsuback`. `onPubrec` is intermediate. Inspect SUBACK return codes for each requested filter. Remove completed application records in the callback, before submitting more work.

`NotReady` means no established session. `Invalid` covers bad topic names, filters, QoS or sizes and empty lists. `Rejected` reports local transport refusal. TCP and WebSocket adapters check bytes accepted by the writer. Reaching the queue high watermark still counts as acceptance of the current packet. Admission gives no guarantee of delivery or application processing. Only `Pending` returns a nonzero identifier.

`Exhausted` means all 65,535 sender identifiers are occupied. Retry after completion. No request waits, queues or writes on this result. The broker logs refused live forwards and preserves unsent offline backlog for retry when an identifier becomes available. The allocator checks the three sender map sizes in constant time. A rotating cursor skips full blocks using 257 byte counters, each covering 255 consecutive identifiers. Only the transaction maps identify occupied slots. Session replay rebuilds counts while resending PUBLISH and PUBREL. Accepted submissions increase one count, terminal acknowledgements decrease it, and the PUBLISH to PUBREL transition preserves it. A blocked cursor can reuse a newly released slot. At most the tail of one partially occupied block and one more block require individual logarithmic map probes. Subscription state costs one map entry per outstanding request.

Use `pendingTransactions()` for the active sender count, including replayed PUBLISH and PUBREL, pending SUBSCRIBE and UNSUBSCRIBE, and zero while disconnected. Count application replies separately. On a stream connection, `sendToPeer("", 0)` reports capacity for the next submission without enqueuing data. A producer can defer new work when this returns false. The writer owns the effective high watermark and queued byte count. Protocol acknowledgements remain independent.

Discard pending subscription requests at disconnect. A persistent session resends outstanding PUBLISH with DUP and PUBREL with their original identifiers and sequence. A successful clean CONNECT discards saved state. Incoming QoS 2 uses an independent namespace. A new broker session retires incomplete incoming exchanges before it can reuse their identifiers.

The session store, queued publications and retained messages preserve arbitrary bytes. Valid UTF-8 payloads keep the JSON string representation, including embedded zero bytes and strings longer than 65,535 bytes. Other payloads use a `message` object containing a `base64` string. Before upgrading, stop writers and back up the client and broker files. String records and the older PUBREL identifier list still load. Do not open a file containing binary objects with a string-only reader. It can discard the entire session on restore and consume the file. Roll back using the backup. The wire payload is unchanged.

Restore checks identifier ranges, ownership, replay sequence, QoS, topic names and the single-field canonical Base64 representation before replacing transaction state. Sequence numbers encode relative order. Restoration ranks them from zero so even the largest unsigned sequence leaves room for new transactions. Legacy entries without a sequence follow explicit entries in recorded order. Incoming QoS 2 identifiers remain independent of outgoing identifiers. For a client with a configured file, an accepted persistent CONNECT consumes valid state and orderly teardown saves it in a new private file. A missing file is valid for a new session. A resumed broker session requires a readable, valid store, even when it contains no transactions (JSON `null`). Truncated, malformed or unreadable stores prevent activation. This includes historical zero-byte files because they cannot distinguish an empty session from an incomplete write. Unknown transaction collections are rejected. Only the broker reader handles the additional offline message queue. A successful explicit clean connection discards the previous store. A failed handshake leaves it untouched. These files provide no crash journal.

The optional final `client::Mqtt` constructor argument is a nonthrowing error callback for failed restoration or saving. Capture only state that outlives the protocol object, as a failed write or close can invoke it during destruction. The client logs failures even without the callback. Failed restoration closes the connection before application activation and leaves the store intact. A failed save is reported during teardown. The endpoint retains its normal reconnect policy. If the broker resumes a session and the file is missing or invalid, activation fails again. Stop retries and restore the matching file or explicitly start a fresh session with matching broker state. Creating an empty file cannot recover outstanding transactions. Use a dedicated file per broker and client ID. Clients without a configured store do not persist transactions across socket replacement.

Use `iot::mqtt::matchTopic("room/value", "room/+")` from `iot/mqtt/Topic.h` for a concrete name. A root wildcard excludes names beginning with a dollar sign. A final multi-level wildcard also matches the parent. Subscription authorization is a separate policy.

Override `void onConnackRejected(const iot::mqtt::packets::Connack& packet)` to record `packet.getReturnCode()` during the callback. Only an accepted connection invokes `onConnack`. A transport failure before CONNACK invokes neither callback. Transport reconnect policy remains with the endpoint.
