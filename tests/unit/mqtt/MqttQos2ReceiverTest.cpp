// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>
#include "MqttTestConnection.h"
#include "iot/mqtt/Session.h"
#include "iot/mqtt/packets/Pubcomp.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/packets/Pubrec.h"
#include "iot/mqtt/packets/Pubrel.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <map>
#include <memory>
// IWYU pragma: no_include <nlohmann/json_fwd.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");

    auto* subscriber = broker->newSession("subscriber", nullptr);
    broker->subscribe("subscriber", "topic", 2);
    BufferContext context(new server::Mqtt("publisher", broker), socket, connectPacket("publisher", true));
    context.process();
    for (const auto& payload : {std::string("first"), std::string("next")}) {
        auto sendAndCheck = [&](const ControlPacket& packet, const ControlPacket& ack) {
            context.output.clear();
            context.receive(packet.serialize());
            result.expectTrue(!context.closed && context.output == ack.serialize(), "receiver acknowledges each QoS 2 packet");
        };
        sendAndCheck(packets::Publish(1, "topic", payload, 2, payload == "next", false), packets::Pubrec(1));
        sendAndCheck(packets::Publish(1, "topic", payload, 2, true, false), packets::Pubrec(1));
        result.expectEqual(payload == "first" ? 0 : 1, subscriber->toJson()["message_queue"].size(), "PUBLISH waits for release");
        sendAndCheck(packets::Pubrel(1), packets::Pubcomp(1));
        sendAndCheck(packets::Pubrel(1), packets::Pubcomp(1));
    }
    const auto queue = subscriber->toJson()["message_queue"];
    result.expectTrue(queue.size() == 2 && queue[0]["message"] == "first" && queue[1]["message"] == "next",
                      "reused identifier delivers both publications once in order");
    Session restored(nlohmann::json{{"pubcomp_packetidentifier_set", {1}}});
    result.expectTrue(!restored.toJson().contains("pubcomp_packetidentifier_set"), "completed identifiers disappear from old stores");
    return result.processResult();
}
