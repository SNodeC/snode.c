// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/client/Mqtt.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {
    class Receiver final : public iot::mqtt::client::Mqtt {
    public:
        using Mqtt::Mqtt;
        std::vector<std::string> messages;

        void onPublish(const iot::mqtt::packets::Publish& packet) override {
            messages.push_back(packet.getMessage());
        }
    };
} // namespace

int main() {
    using namespace tests::mqtt;
    using namespace iot::mqtt;
    tests::support::TestResult result;
    FakeSocketConnection socket(1, "mqtt");
    for (const auto size : {0, 1, 65534, 65535, 65536, 65537, 1048576}) {
        std::string payload(size, '\0');
        for (int i = 0; i < size; ++i) {
            payload[i] = static_cast<char>(255 - i % 256);
        }
        for (const bool fragment : {false, true}) {
            auto broker = std::make_shared<server::broker::Broker>(2, "");
            BufferContext server(new server::Mqtt("server", broker), socket, connectPacket("sink", true));
            server.process();
            auto* receiver = new Receiver("client", "sink", 0, "");
            BufferContext peer(receiver, socket, server.output);
            peer.process();
            server.output.clear();
            broker->subscribe("sink", "a/b", 1);
            BufferContext publisher(new server::Mqtt("source", broker), socket, connectPacket("source", true));
            publisher.process();
            const auto deliver = [fragment](BufferContext& target, const std::vector<char>& wire) {
                std::size_t offset = 0;
                while (offset < wire.size()) {
                    const auto end = fragment ? std::min(wire.size(), offset + (offset < 16 ? 1 : 4093)) : wire.size();
                    target.receive({wire.begin() + offset, wire.begin() + end});
                    offset = end;
                }
            };
            deliver(publisher, packets::Publish(9, "a/b", payload, 1, false, false).serialize());
            deliver(peer, server.output);
            result.expectTrue(!peer.closed && !publisher.closed && receiver->messages == std::vector{payload} &&
                                  peer.output == packets::Puback(1).serialize(),
                              "binary PUBLISH through broker, size " + std::to_string(size));
        }
    }
    for (const auto& wire : std::vector<std::vector<char>>{{0x30, char(255), char(255), char(255), char(255)},
                                                           {0x30, 1, 0},
                                                           {0x30, 3, 0, 4, 'a', 'b', 'c', 'd'},
                                                           {0x32, 4, 0, 1, 't', 0, 1},
                                                           {0x30, 4, 0, 5},
                                                           {0x32, 5, 0, 1, 't', 0, 0}}) {
        auto* receiver = new Receiver("client", "sink", 0, "");
        BufferContext peer(receiver, socket, packets::Connack(0, 0).serialize());
        peer.process();
        peer.receive(wire);
        result.expectTrue(peer.closed && receiver->messages.empty() && peer.output.empty(),
                          "reject impossible PUBLISH length or identifier");
    }
    return result.processResult();
}
