// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Connect.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <list>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");

    for (bool oldClean : {false, true}) {
        for (bool newClean : {false, true}) {
            const std::string id = std::string("shared-") + (oldClean ? "clean" : "persistent") + (newClean ? "-new" : "-resume");
            auto* wills = broker->newSession("observer", nullptr);
            broker->subscribe("observer", "will", 1);
            auto old =
                std::make_unique<BufferContext>(new server::Mqtt("old", broker),
                                                socket,
                                                packets::Connect(id, 0, oldClean, "will", "closed", 1, false, "", "", false).serialize());
            old->process();
            broker->subscribe(id, "topic", 1);
            auto* successor = new server::Mqtt("new", broker);
            BufferContext current(successor, socket, connectPacket(id, newClean));
            current.process();
            const bool resumed = !oldClean && !newClean;
            result.expectTrue(old->closed && !current.closed && current.output == packets::Connack(0, resumed).serialize(),
                              "takeover disconnects the owner and acknowledges the correct session");
            old.reset();
            result.expectTrue(broker->isActiveSession(id, successor) && broker->getSubscriptions(id).empty() != resumed,
                              "old destruction respects the successor and its subscriptions");
            const auto queue = wills->toJson()["message_queue"];
            result.expectTrue(queue.size() == 1 && queue[0]["message"] == "closed", "old connection publishes its will exactly once");
        }
    }
    return result.processResult();
}
