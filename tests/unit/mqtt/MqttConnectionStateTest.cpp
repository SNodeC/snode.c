// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "core/EventLoop.h"
#include "core/EventMultiplexer.h"
#include "core/TimerEventPublisher.h"
#include "iot/mqtt/client/Mqtt.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    auto broker = std::make_shared<server::broker::Broker>(2, "");
    for (const auto& packet : {packets::Puback(1).serialize(), packets::Publish(1, "topic", "", 2, false, false).serialize()}) {
        BufferContext context(new server::Mqtt("server", broker), socket, packet);
        context.process();
        result.expectTrue(context.closed && context.output.empty(), "server closes before acknowledging a packet preceding CONNECT");
    }
    {
        auto* owner = new server::Mqtt("server", broker);
        BufferContext context(owner, socket, connectPacket("first", true));
        context.process();
        const auto accepted = packets::Connack(0, 0).serialize();
        result.expectTrue(context.output == accepted && broker->getSessionOwner("first") == owner, "first CONNECT establishes the session");
        context.receive(connectPacket("second", true));
        result.expectTrue(context.closed && context.output == accepted && !broker->hasSession("second"),
                          "second CONNECT closes without another CONNACK or session");
    }
    result.expectTrue(!broker->hasSession("first"), "closing releases the first clean session");
    {
        BufferContext context(new client::Mqtt("client", "first", 0, ""), socket, packets::Puback(1).serialize());
        context.process();
        result.expectTrue(context.closed && context.output.empty(), "client requires CONNACK first");
    }
    for (uint8_t code : {0, 2}) {
        BufferContext context(new client::Mqtt("client", "first", 0, ""), socket, packets::Connack(code, 0).serialize());
        context.process();
        if (code == 0) {
            result.expectTrue(!context.closed && core::EventLoop::instance().getEventMultiplexer().getTimerEventPublisher().empty(),
                              "accepted zero keepalive leaves the timer publisher empty");
        }
        context.receive(packets::Connack(0, 0).serialize());
        result.expectTrue(context.closed, "client closes on repeated CONNACK");
    }
    for (bool invalidQoS : {false, true}) {
        auto* client = new client::Mqtt("client", "first", 0, "");
        BufferContext context(client, socket, {});
        client->sendConnect(true, "will", "", invalidQoS ? 3 : 1, false, "", invalidQoS ? "" : "password");
        result.expectTrue(context.closed && context.output.empty(), "invalid client CONNECT closes without writing");
    }
    {
        auto* client = new client::Mqtt("client", "first", 0, "");
        BufferContext context(client, socket, {});
        client->sendConnect(true, "", "", 3, true, "", "");
        result.expectTrue(!context.closed && context.output == connectPacket("first", true),
                          "CONNECT without a will ignores will QoS and retain");
    }
    {
        auto* client = new client::Mqtt("client", "first", 0, "");
        BufferContext context(client, socket, {});
        client->sendConnect(true, "", "payload", 1, false, "", "");
        result.expectTrue(context.closed && context.output.empty(),
                          "a will message without a topic closes the connection without writing CONNECT");
    }
    return result.processResult();
}
