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

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {
    class Client final : public iot::mqtt::client::Mqtt {
    public:
        using Mqtt::Mqtt;
        std::vector<int> events;
        void onConnack(const iot::mqtt::packets::Connack&) override {
            events.push_back(0);
        }
        void onConnackRejected(const iot::mqtt::packets::Connack& packet) override {
            events.push_back(packet.getReturnCode());
        }
        void onDisconnected() override {
            events.push_back(-1);
        }
    };
} // namespace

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
    for (const uint32_t limit : {0U, 1U, 2U}) {
        auto* mqtt = new client::Mqtt("client", "first", 0, "");
        mqtt->setMaximumRemainingLength(limit);
        BufferContext context(mqtt, socket, {});
        context.receive({0x20});
        result.expectTrue(!context.closed, "first byte of CONNACK needs the remaining length");
        context.receive({0x02});
        result.expectTrue(context.closed == (limit == 1), "client enforces the limit before the CONNACK body");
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
    for (int code : {-1, 1, 2, 3, 4, 5, 0}) {
        auto* client = new Client("fresh", "id", 0, "");
        BufferContext context(client, socket, {});
        context.onConnected();
        client->sendConnect(true, "", "", 0, false, "", "");
        result.expectTrue(client->events.empty(), "transport connection does not establish a session");
        if (code >= 0) {
            context.receive(packets::Connack(code, 0).serialize());
            result.expectTrue(client->events == std::vector{code} && !context.ended && !context.closed &&
                                  context.output == connectPacket("id", true),
                              "one matching callback, no implicit retry or shutdown");
            result.expectTrue((client->sendPublish("t", "", 0, false).status == Mqtt::Submission::Status::Submitted) == (code == 0),
                              "only acceptance enables sending");
        }
        context.onDisconnected();
        result.expectTrue(client->events == (code < 0 ? std::vector{-1} : std::vector{code, -1}), "transport loss carries no broker code");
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
