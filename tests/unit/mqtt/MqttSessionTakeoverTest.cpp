// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"
int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");

    for (bool oldClean : {false, true}) {
        for (bool newClean : {false, true}) {
            const std::string id = "shared";
            auto old = std::make_unique<BufferContext>(new server::Mqtt("old", broker), socket, connectPacket(id, oldClean));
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
            broker->deleteSession(id);
        }
    }
    return result.processResult();
}
