// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <nlohmann/json.hpp>

int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");

    broker->publish("origin", "topic", "retained", 1, true);
    {
        BufferContext current(new server::Mqtt("original", broker), socket, connectPacket("subscriber", false));
        current.process();
        current.output.clear();
        broker->subscribe("subscriber", "topic", 1);
        result.expectTrue(current.output == packets::Publish(1, "topic", "retained", 1, false, true).serialize(),
                          "subscription receives retained publication");
        current.receive(packets::Puback(1).serialize());
    }
    broker->publish("origin", "topic", "queued", 1, false);
    BufferContext resumed(new server::Mqtt("resumed", broker), socket, connectPacket("subscriber", false));
    resumed.process();
    auto expected = packets::Connack(0, 1).serialize();
    const auto queued = packets::Publish(1, "topic", "queued", 1, false, false).serialize();
    expected.insert(expected.end(), queued.begin(), queued.end());
    result.expectTrue(!resumed.closed && resumed.output == expected, "resume sends only CONNACK and the queued publication");
    const std::string binary = std::string(65535, '\0') + "\xff\x80";
    broker->publish("origin", "topic", binary, 1, false);
    resumed.receive(packets::Publish(2, "topic", binary, 2, false, false).serialize());
    auto* session = broker->renewSession("subscriber", nullptr);
    broker->publish("origin", "topic", binary, 1, false);
    try {
        const auto saved = nlohmann::json::parse(session->toJson().dump());
        auto restored = std::make_shared<server::broker::Broker>(2, "");
        auto* loaded = restored->newSession("subscriber", nullptr);
        loaded->fromJson(saved);
        BufferContext replay(new server::Mqtt("replay", restored), socket, connectPacket("subscriber", false));
        replay.process();
        auto bytes = packets::Connack(0, 1).serialize();
        for (const auto& packet : {packets::Publish(1, "topic", "queued", 1, true, false),
                                   packets::Publish(2, "topic", binary, 1, true, false),
                                   packets::Publish(3, "topic", binary, 1, false, false)}) {
            const auto wire = packet.serialize();
            bytes.insert(bytes.end(), wire.begin(), wire.end());
        }
        result.expectTrue(replay.output == bytes, "JSON round trip preserves binary in-flight and offline payloads and identifiers");
        result.expectTrue(loaded->toJson().at("incoming_publish_map") == saved.at("incoming_publish_map"),
                          "inbound QoS 2 survives with the same numeric identifier");
        const auto text = std::string(65537, '\0');
        const server::broker::Message message("origin", "topic", text, 1, false);
        result.expectTrue(message.toJson().at("message") == text, "JSON-compatible payloads retain the original string representation");
    } catch (const nlohmann::json::exception& error) {
        result.expectTrue(false, error.what());
    }
    server::broker::Message invalid;
    bool rejected = false;
    try {
        invalid.fromJson({{"origin_client_id", ""}, {"topic", "topic"}, {"qos", 1}, {"message", {{"base64", "AA=!"}}}});
    } catch (const nlohmann::json::type_error&) {
        rejected = true;
    }
    result.expectTrue(rejected, "corrupt base64 cannot silently become a shorter payload");
    return result.processResult();
}
