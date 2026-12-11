// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"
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
    return result.processResult();
}
