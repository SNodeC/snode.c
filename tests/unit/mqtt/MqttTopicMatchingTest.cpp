// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/Topic.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "iot/mqtt/server/broker/RetainTree.h"
#include "tests/support/TestResult.h"

#include <cstdint>
#include <initializer_list>
#include <list>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <tuple>
#include <vector>
int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");

    // Exercise each filter both before and after the retained publication.
    for (const auto& [filter, name, matches] : std::initializer_list<std::tuple<std::string, std::string, bool>>{
             {"sport/+", "sport/", true}, {"sport/+", "sport", false}, {"sport", "sport/", false}, {"sport/", "sport", false},
             {"sport/#", "sport", true},  {"#", "$SYS/x", false},      {"+/x", "$SYS/x", false},   {"$SYS/+", "$SYS/x", true},
             {"a/+", "a/$x", true},       {"+/+", "/", true},          {"a/+/+", "a//", true},     {"a/+/+", "a/", false},
             {"a/+/#", "a/", true},       {"a/#", "ab", false},        {"/#", "/", true},          {"/+", "/x", true},
             {"+", "/", false},           {"a", "A", false},           {"$SYS/#", "$SYS", true},   {"$SYS/#", "$OTHER", false},
             {"+/#", "$x", false},        {"ä/+", "ä/λ", true},        {"é", "e\xcc\x81", false},  {"#", "a/b", true}}) {
        result.expectTrue(matchTopic(name, filter) == matches, filter + " direct match " + name);
        server::broker::Broker isolated(2, "");
        auto* live = isolated.newSession("live", nullptr);
        auto* late = isolated.newSession("late", nullptr);
        isolated.subscribe("live", filter, 1);
        isolated.publish("origin", name, "payload", 1, true);
        isolated.subscribe("late", filter, 1);
        for (auto* session : {live, late}) {
            result.expectEqual(matches ? 1 : 0, session->toJson()["message_queue"].size(), filter + " matching " + name);
        }
    }
    {
        BufferContext reader(new server::Mqtt("reader", broker), socket, connectPacket("reader", true));
        reader.process();
        broker->subscribe("reader", "room/temp", 0);
        broker->subscribe("reader", "room/+", 2);
        broker->subscribe("reader", "room/#", 1);

        auto* offline = broker->newSession("offline", nullptr);
        broker->subscribe("offline", "room/temp", 1);
        broker->subscribe("offline", "room/#", 1);

        std::uint16_t packetId = 0;
        for (const auto publishQoS : std::initializer_list<std::uint8_t>{2, 2, 1}) {
            reader.output.clear();
            broker->publish("sensor", "room/temp", "value", publishQoS, false);
            const auto expected = packets::Publish(++packetId, "room/temp", "value", publishQoS, false, false).serialize();
            result.expectTrue(reader.output == expected, "one PUBLISH per publication at the highest matching QoS capped by publish QoS");
        }

        const auto queued = server::broker::Message("sensor", "room/temp", "value", 1, false).toJson();
        result.expectTrue(offline->toJson()["message_queue"] == nlohmann::json::array({queued, queued, queued}),
                          "offline client queues each publication once at its own highest matching QoS");
    }
    {
        server::broker::RetainTree restored(nullptr);
        const auto message = server::broker::Message("origin", "sport/", "legacy", 1, true).toJson();
        restored.fromJson({{"topic_level", {{"sport", {{"message", message}}}}}});
        result.expectTrue(restored.getRetainTree().size() == 1 && restored.getRetainTree().front().first == "sport/",
                          "legacy retained topic restores its recorded trailing slash");
        restored.release("sport/");
        result.expectTrue(restored.getRetainTree().empty(), "restored retained message can be released at its original topic");
    }
    for (const std::string filter : {"sport#", "a+/b", ""}) {
        result.expectTrue(broker->subscribe("client", filter, 1) == SUBSCRIPTION_FAILURE, "broker rejects invalid filter");
    }
    for (const std::string filter : {"", "#/b", "a/#/", "a+", "a/#b", "++", "\xff"}) {
        result.expectTrue(!matchTopic("a/b", filter), "invalid filter never matches");
    }
    for (const std::string topic : {"", "+", "#", "a/#", "a+b", "\xc0\x80"}) {
        result.expectTrue(!matchTopic(topic, "#"), "invalid topic never matches");
    }
    const std::string nul("a\0b", 3);
    result.expectTrue(!matchTopic(nul, "#") && !matchTopic("a", nul), "embedded null rejected");
    const std::string longest(65535, 'a');
    result.expectTrue(matchTopic(longest, longest) && !matchTopic(longest + "x", "#") && !matchTopic(longest, longest + "/#"),
                      "UTF-8 byte limit applies to both inputs");
    auto* subscriber = broker->newSession("distinct", nullptr);
    broker->subscribe("distinct", "sport", 1);
    broker->subscribe("distinct", "sport/", 1);
    broker->unsubscribe("distinct", "sport/");
    result.expectTrue(broker->getSubscriptions("distinct") == std::list<std::string>{"sport"},
                      "unsubscribe distinguishes the trailing level");
    broker->publish("origin", "sport", "parent", 1, true);
    broker->publish("origin", "sport/", "child", 1, true);
    broker->publish("origin", "sport/", "", 1, true);
    result.expectTrue(broker->getRetainTree().size() == 1 && broker->getRetainTree().front().first == "sport",
                      "release preserves the parent retained message");
    result.expectTrue(subscriber->toJson()["message_queue"].size() == 1, "unsubscribed empty level receives nothing");
    for (const std::string topic : {"bad/+", "bad/#"}) {
        BufferContext peer(new server::Mqtt("publisher", broker), socket, connectPacket("publisher", true));
        peer.process();
        peer.output.clear();
        peer.receive(packets::Publish(1, topic, "invalid", 1, false, true).serialize());
        result.expectTrue(peer.closed && peer.output.empty(), "wildcard PUBLISH closes without an acknowledgement");
        broker->publish("internal", topic, "invalid", 1, true);
        result.expectTrue(broker->getRetainTree().size() == 1, "invalid internal publication cannot be retained");
    }
    return result.processResult();
}
