// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "iot/mqtt/server/broker/Broker.h"
#include "iot/mqtt/server/broker/Message.h"
#include "iot/mqtt/server/broker/RetainTree.h"
#include "iot/mqtt/server/broker/Session.h"
#include "log/Logger.h"
#include "tests/support/TestResult.h"

#include <nlohmann/json.hpp>
#include <string>
#include <utility>

int main() {
    tests::support::TestResult result;
    logger::Logger::init();
    logger::LogManager::init();
    logger::LogManager::setGlobalLevel(logger::LogLevel::Off);
    using namespace iot::mqtt::server::broker;
    const std::string payload(1048576, 'p');
    const std::string topic = "deep/" + std::string(128, 't') + "/leaf";
    Message source("origin", topic, payload, 1, true);
    const char* data = source.getMessage().data();
    Message moved(std::move(source));
    result.expectTrue(moved.getMessage().data() == data && moved.getMessage() == payload,
                      "message construction transfers the existing owned payload storage");
    Message assigned;
    assigned = std::move(moved);
    result.expectTrue(assigned.getMessage().data() == data && assigned.getTopic() == topic,
                      "message assignment transfers payload and topic ownership");
    Broker broker(2, "");
    auto* exact = broker.newSession("exact", nullptr);
    auto* plus = broker.newSession("plus", nullptr);
    auto* hash = broker.newSession("hash", nullptr);
    result.expectEqual(1, broker.subscribe("exact", topic, 1), "exact subscription accepted");
    result.expectEqual(1, broker.subscribe("plus", "deep/+/leaf", 1), "single-level wildcard accepted");
    result.expectEqual(1, broker.subscribe("hash", "deep/#", 1), "multi-level wildcard accepted");
    broker.publish("origin", topic, payload, 1, true);
    for (const auto* session : {exact, plus, hash}) {
        const auto snapshot = session->toJson();
        result.expectTrue(snapshot["message_queue"].size() == 1, "every matching offline subscriber retains one publication");
        if (snapshot["message_queue"].size() == 1) {
            result.expectTrue(snapshot["message_queue"][0]["message"] == payload,
                              "fan-out preserves an independent complete payload for every subscriber");
        }
    }
    auto* late = broker.newSession("late", nullptr);
    result.expectEqual(1, broker.subscribe("late", "deep/#", 1), "late subscription accepted");
    result.expectTrue(late->toJson()["message_queue"].size() == 1, "late subscriber receives the retained publication");
    result.expectTrue(broker.getRetainTree().size() == 1 && broker.getRetainTree().front().second.first == payload,
                      "retained payload remains available after fan-out");
    broker.unsubscribe("exact", topic);
    broker.publish("origin", topic, "replacement", 1, true);
    result.expectTrue(exact->toJson()["message_queue"].size() == 1, "exact unsubscribe removes only its subscription");
    result.expectTrue(plus->toJson()["message_queue"].size() == 2 && hash->toJson()["message_queue"].size() == 2,
                      "wildcard subscriptions survive an exact unsubscribe");
    broker.publish("origin", topic, "", 1, true);
    result.expectTrue(broker.getRetainTree().empty(), "empty retained publication releases the retained owner");
    RetainTree tree(nullptr);
    for (const std::string edge : {std::string("/"), std::string("trailing/"), std::string("prefix//leaf")}) {
        tree.retain(Message("origin", edge, "edge-payload", 1, true));
    }
    RetainTree restored(nullptr);
    restored.fromJson(tree.toJson());
    result.expectTrue(restored.toJson() == tree.toJson(), "retained persistence preserves empty topic levels and trailing separators");
    for (const std::string edge : {std::string("/"), std::string("trailing/"), std::string("prefix//leaf")}) {
        restored.release(edge);
    }
    result.expectTrue(restored.getRetainTree().empty(), "release handles all persisted edge-topic suffixes");
    logger::Logger::shutdown();
    return result.processResult();
}
