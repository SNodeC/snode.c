// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>
#include "MqttTestConnection.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/packets/Pubrec.h"
#include "iot/mqtt/packets/Pubrel.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <algorithm>
#include <compare>
#include <cstdint>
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

    const std::string id = "resend";
    const auto publish = [](uint16_t pid) {
        return packets::Publish(pid, "topic", std::to_string(pid), 2, true, false).serialize();
    };
    {
        auto* sender = new server::Mqtt("sender", broker);
        BufferContext context(sender, socket, connectPacket(id, false));
        context.process();
        for (int n = 1; n <= 5; ++n) {
            sender->sendPublish("topic", std::to_string(n), n == 1 ? 1 : 2, false);
        }
        context.receive(packets::Puback(1).serialize());
        for (uint16_t pid : {5, 4, 5}) {
            context.receive(packets::Pubrec(pid).serialize());
        }
    }
    {
        auto* sender = new server::Mqtt("sender", broker);
        BufferContext context(sender, socket, connectPacket(id, false));
        context.process();
        sender->sendPublish("topic", "1", 2, false);
    }
    auto* session = broker->renewSession(id, nullptr);
    auto saved = session->toJson();
    const auto checkResume = [&](const nlohmann::json& store, std::vector<uint16_t> publications, std::vector<uint16_t> releases) {
        auto restored = std::make_shared<server::broker::Broker>(2, "");
        restored->newSession(id, nullptr)->fromJson(store);
        auto* sender = new server::Mqtt("restored", restored);
        BufferContext context(sender, socket, connectPacket(id, false));
        context.process();
        auto expected = packets::Connack(0, 1).serialize();
        const auto append = [&](const std::vector<char>& wire) {
            expected.insert(expected.end(), wire.begin(), wire.end());
        };
        for (auto pid : publications) {
            append(publish(pid));
        }
        for (auto pid : releases) {
            append(packets::Pubrel(pid).serialize());
        }
        result.expectTrue(!context.closed && context.output == expected, "restored PUBLISH and PUBREL follow their original orders");
        sender->sendPublish("topic", "later", 1, false);
        const auto updated = restored->renewSession(id, sender)->toJson();
        const auto& entries = updated.at("publish_map");
        uint64_t latest = 0;
        for (const auto& entry : entries) {
            if (entry.at("message") == "later") {
                latest = entry.at("sequence");
            }
        }
        for (const auto& entry : entries) {
            if (entry.at("message") != "later") {
                result.expectTrue(entry.at("sequence") < latest, "new PUBLISH follows loaded PUBLISH sequence");
            }
        }
        for (const auto& entry : updated.at("pubrel_map")) {
            result.expectTrue(entry.at("sequence") < latest, "new PUBLISH follows loaded PUBREL sequence");
        }
    };
    checkResume(saved, {2, 3, 1}, {5, 4});
    auto extended = saved;
    extended["publish_map"][0]["sequence"] = UINT64_MAX;
    checkResume(extended, {2, 3, 1}, {5, 4});
    extended["publish_map"][0].erase("sequence");
    checkResume(extended, {2, 3, 1}, {5, 4});
    auto& entries = saved["publish_map"];
    std::reverse(entries.begin(), entries.end());
    for (auto& entry : entries) {
        entry.erase("sequence");
    }
    saved.erase("pubrel_map");
    saved["pubrel_packetidentifier_set"] = {5, 4};
    checkResume(saved, {3, 2, 1}, {5, 4});
    return result.processResult();
}
