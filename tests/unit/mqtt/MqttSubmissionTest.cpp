// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "MqttTestConnection.h"
#include "iot/mqtt/MqttContext.h"
#include "iot/mqtt/SocketContext.h"
#include "iot/mqtt/client/Mqtt.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Pubcomp.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/packets/Pubrec.h"
#include "iot/mqtt/packets/Pubrel.h"
#include "iot/mqtt/packets/Suback.h"
#include "iot/mqtt/packets/Subscribe.h"
#include "iot/mqtt/packets/Unsuback.h"
#include "log/Logger.h"
#include "tests/support/SemanticLogCapture.h"
#include "tests/support/TestResult.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <list>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {
    using namespace iot::mqtt;
    class FullSocket final : public tests::mqtt::FakeSocketConnection {
    public:
        using FakeSocketConnection::FakeSocketConnection;
        bool sendToPeer(const char*, std::size_t length) override {
            if (enabled) {
                queued += length;
            }
            return false; // No more capacity, including after a successful enqueue.
        }
        std::size_t getTotalQueued() const override {
            return queued;
        }
        std::size_t readFromPeer(char* chunk, std::size_t length) override {
            const auto count = std::min(length, input.size());
            std::copy_n(input.begin(), count, chunk);
            input.erase(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(count));
            return count;
        }
        bool enabled = true;
        std::size_t queued = 0;
        std::vector<char> input;
    };

    class Sender final : public client::Mqtt {
    public:
        using Mqtt::Mqtt;
        using Mqtt::mqttContext;
        std::vector<uint16_t> completed;
        std::vector<uint16_t> received;
        std::string message;
        void onPuback(const packets::Puback& packet) override {
            completed.push_back(packet.getPacketIdentifier());
        }
        void onPubcomp(const packets::Pubcomp& packet) override {
            completed.push_back(packet.getPacketIdentifier());
        }
        void onSuback(const packets::Suback& packet) override {
            completed.push_back(packet.getPacketIdentifier());
        }
        void onUnsuback(const packets::Unsuback& packet) override {
            completed.push_back(packet.getPacketIdentifier());
        }
        void onPublish(const packets::Publish& packet) override {
            received.push_back(packet.getPacketIdentifier());
            message = packet.getMessage();
        }
    };
} // namespace

int main() {
    using namespace tests::mqtt;
    using Status = Mqtt::Submission::Status;
    tests::support::TestResult result;
    result.expectTrue(Mqtt::Submission{}.status == Status::Rejected, "an empty result cannot indicate admission");
    {
        FullSocket transport(2, "full");
        auto* sender = new Sender("sender", "id", 0, "");
        SocketContext context(&transport, sender);
        transport.input = packets::Connack(0, 0).serialize();
        sender->mqttContext->onReceivedFromPeer();
        const auto sent = sender->sendPublish("t", "data", 1, false);
        transport.input = packets::Puback(1).serialize();
        sender->mqttContext->onReceivedFromPeer();
        result.expectTrue(sent.status == Status::Pending && sent.packetIdentifier == 1 && sender->completed == std::vector<uint16_t>{1},
                          "crossing the high watermark preserves the accepted transaction");
        transport.enabled = false;
        result.expectTrue(sender->sendPublish("t", "data", 1, false).status == Status::Rejected, "disabled writer refused the packet");
    }
    FakeSocketConnection socket(1, "socket");
    const std::list<Topic> filters{{"room/+", 1}};
    const std::list<std::string> names{"room/+"};
    auto* client = new Sender("sender", "id", 0, "");
    BufferContext wire(client, socket, {});
    result.expectTrue(client->pendingTransactions() == 0, "inactive sender has no live transactions");
    result.expectTrue(client->sendSubscribe(filters).status == Status::NotReady &&
                          client->sendUnsubscribe(names).status == Status::NotReady &&
                          client->sendPublish("t", "", 0, false).status == Status::NotReady && wire.output.empty(),
                      "no sends before CONNACK");
    wire.receive(packets::Connack(0, 0).serialize());
    result.expectTrue(client->sendPublish("+", "", 1, false).status == Status::Invalid &&
                          client->sendPublish("t", "", 3, false).status == Status::Invalid &&
                          client->sendSubscribe({}).status == Status::Invalid &&
                          client->sendUnsubscribe({"a#"}).status == Status::Invalid && wire.output.empty(),
                      "bad submissions never hit wire");
    for (uint16_t offset : {0, 4}) {
        const auto fire = client->sendPublish("t", "", 0, false);
        result.expectTrue(fire.status == Status::Submitted && !fire.packetIdentifier, "QoS 0 has no identifier");
        wire.output.clear();
        const auto sub = client->sendSubscribe(filters);
        result.expectTrue(sub.status == Status::Pending && sub.packetIdentifier == offset + 1 &&
                              wire.output == packets::Subscribe(sub.packetIdentifier, filters).serialize(),
                          "id matches subscription on wire");
        result.expectTrue(client->sendPublish("t", "", 1, false).packetIdentifier == offset + 2 &&
                              client->sendUnsubscribe(names).packetIdentifier == offset + 3 &&
                              client->sendPublish("t", "", 2, false).packetIdentifier == offset + 4,
                          "shared sequence");
    }
    wire.output.clear();
    wire.receive(packets::Pubcomp(4).serialize());
    wire.receive(packets::Pubrec(2).serialize());
    wire.receive(packets::Puback(4).serialize());
    wire.receive(packets::Unsuback(1).serialize());
    wire.receive(packets::Suback(3, {1}).serialize());
    result.expectTrue(client->completed.empty() && wire.output.empty(), "unrelated responses leave live transactions intact");
    for (int i = 0; i < 2; ++i) {
        wire.output.clear();
        wire.receive(packets::Pubrec(4).serialize());
        result.expectTrue(wire.output == packets::Pubrel(4).serialize(), "duplicate PUBREC retransmits PUBREL");
    }
    result.expectTrue(client->pendingTransactions() == 8, "PUBREC preserves sender occupancy, QoS 0 does not reserve a slot");
    wire.receive(packets::Publish(4, "t", "incoming", 2, false, false).serialize());
    wire.receive(packets::Pubrel(4).serialize());
    result.expectTrue(client->received == std::vector<uint16_t>{4}, "independent inbound QoS2 id");
    bool unique = true;
    for (unsigned i = 9; i <= UINT16_MAX; ++i) {
        const auto pending = client->sendUnsubscribe(names);
        unique = unique && pending.status == Status::Pending && pending.packetIdentifier == i;
    }
    wire.output.clear();
    result.expectTrue(unique && client->sendSubscribe(filters).status == Status::Exhausted &&
                          client->sendPublish("t", "", 1, false).status == Status::Exhausted &&
                          client->sendUnsubscribe(names).status == Status::Exhausted && wire.output.empty(),
                      "bounded exhaustion, no write");
    result.expectTrue(client->sendPublish("t", "", 0, false).status == Status::Submitted, "QoS 0 independent of exhaustion");
    wire.receive(packets::Pubcomp(4).serialize());
    wire.receive(packets::Pubcomp(4).serialize());
    result.expectTrue(client->sendSubscribe(filters).packetIdentifier == 4, "wrap past all occupied operation kinds to released PUBREL");
    for (unsigned round = 0; round < 2; ++round) {
        wire.receive(packets::Unsuback(7).serialize());
        wire.receive(packets::Puback(2).serialize());
        wire.receive(packets::Suback(1, {0x80}).serialize());
        wire.receive(packets::Pubrec(8).serialize());
        wire.receive(packets::Pubcomp(8).serialize());
    }
    result.expectTrue(client->completed == std::vector<uint16_t>{4, 7, 2, 1, 8},
                      "correlate terminal replies once, including rejected subscription");
    wire.accept = false;
    result.expectTrue(client->sendPublish("t", "", 1, false).status == Status::Rejected &&
                          client->sendSubscribe(filters).status == Status::Rejected,
                      "failed writes release identifiers");
    wire.accept = true;
    for (int i = 0; i < 4; ++i) {
        result.expectTrue(client->sendSubscribe(filters).status == Status::Pending, "all four slots reusable");
    }
    wire.onDisconnected();
    result.expectTrue(client->pendingTransactions() == 0, "disconnect releases active occupancy");
    result.expectTrue(client->sendSubscribe(filters).status == Status::NotReady, "disconnect invalidates sender");
    const std::string payload{"data\0\xff", 6};
    const auto file = std::filesystem::temp_directory_path() / ("mqtt-" + std::to_string(getpid()) + ".json");
    int failures = 0;
    const auto connect = [&](bool resumed, bool clean, bool expected) {
        auto* sender = new Sender("store", "id", 0, file.string(), [&failures] {
            ++failures;
        });
        BufferContext context(sender, socket, {});
        sender->sendConnect(clean, "", "", 0, false, "", "");
        context.receive(packets::Connack(0, resumed).serialize());
        result.expectTrue(context.closed != expected &&
                              (sender->sendPublish("t", "test", 0, false).status == Status::Submitted) == expected,
                          "only a valid session can admit publications");
    };
    connect(true, false, false);
    result.expectTrue(failures == 1 && !std::filesystem::exists(file), "missing state cannot silently resume a broker session");
    connect(false, false, true);
    connect(true, false, true);
    result.expectTrue(failures == 1 && std::filesystem::file_size(file) > 0, "first use and explicit empty session round-trip");
    for (const auto& corrupt : {"{", R"({"publish_map":[{}]})", R"({"publish_ma":[{"packet_identifier":5}]})"}) {
        std::ofstream(file) << corrupt;
        connect(true, false, false);
        result.expectTrue(std::filesystem::file_size(file) == std::string_view(corrupt).size(), "failed restore preserves the store");
    }
    connect(false, true, true);
    result.expectTrue(failures == 4 && !std::filesystem::exists(file), "intentional clean start discards saved state");
    {
        auto* sender = new Sender("store", "id", 0, file.string(), [&failures] {
            ++failures;
        });
        BufferContext context(sender, socket, packets::Connack(0, 0).serialize());
        context.process();
        std::filesystem::create_directory(file);
    }
    result.expectTrue(failures == 5 && std::filesystem::is_directory(file), "save failure is reported without overwriting a replacement");
    connect(true, false, false);
    result.expectTrue(failures == 6, "unusable store blocks session resumption");
    std::filesystem::remove(file);
    for (const bool resumed : {true, false}) {
        {
            auto* sender = new Sender("first", "id", 0, file.string());
            BufferContext context(sender, socket, {});
            sender->sendConnect(false, "", "", 0, false, "", "");
            context.receive(packets::Connack(0, 0).serialize());
            sender->sendPublish("t", payload, 1, false);
            sender->sendPublish("t", "next", 2, false);
            context.receive(packets::Pubrec(2).serialize());
            context.receive(packets::Publish(1, "t", "previous", 2, false, false).serialize());
            result.expectTrue(sender->received.empty(), "incoming QoS 2 awaits PUBREL");
        }
        auto* sender = new Sender("second", "id", 0, file.string());
        BufferContext context(sender, socket, {});
        sender->sendConnect(false, "", "", 0, false, "", "");
        context.output.clear();
        context.receive(packets::Connack(0, resumed).serialize());
        auto replay = packets::Publish(1, "t", payload, 1, true, false).serialize();
        const auto rel = packets::Pubrel(2).serialize();
        replay.insert(replay.end(), rel.begin(), rel.end());
        result.expectTrue(sender->pendingTransactions() == 2, "replayed sender exchanges count independently of incoming state");
        result.expectTrue(context.output == replay, "persistent senders replay PUBLISH and PUBREL regardless of Session Present");
        if (!resumed) {
            context.receive(packets::Publish(1, "t", "current", 2, false, false).serialize());
        }
        context.receive(packets::Pubrel(1).serialize());
        context.receive(packets::Pubrel(1).serialize());
        result.expectTrue(sender->received == std::vector<uint16_t>{1} && sender->message == (resumed ? "previous" : "current"),
                          "incoming identifier belongs to the broker session that owns the exchange");
        context.receive(packets::Puback(1).serialize());
        context.receive(packets::Pubcomp(2).serialize());
        result.expectTrue(sender->pendingTransactions() == 0, "replayed exchanges release their slots on terminal acknowledgement");
    }
    std::filesystem::remove(file);
    for (int i = 0; i < 4; ++i) {
        auto* sender = new Sender("session", "id", 0, file.string());
        BufferContext context(sender, socket, {});
        sender->sendConnect(i == 2, "", "", 0, false, "", "");
        context.output.clear();
        context.receive(packets::Connack(0, i == 1).serialize());
        if (i == 1) {
            auto replay = packets::Publish(1, "t", payload, 1, true, false).serialize();
            const auto rel = packets::Pubrel(2).serialize();
            replay.insert(replay.end(), rel.begin(), rel.end());
            result.expectTrue(context.output == replay && sender->sendSubscribe(filters).packetIdentifier == 3,
                              "replay only PUBLISH and PUBREL, old SUBSCRIBE was connection scoped");
        } else {
            result.expectTrue(context.output.empty() && sender->sendPublish("t", payload, 1, false).packetIdentifier == 1,
                              "clean start and subsequent connection retain no prior identifiers");
            sender->sendPublish("t", "", 2, false);
            context.receive(packets::Pubrec(2).serialize());
            sender->sendSubscribe(filters);
        }
        sender->sendDisconnect();
        result.expectTrue(context.ended && sender->sendUnsubscribe(names).status == Status::NotReady, "no submissions after DISCONNECT");
    }
    {
        std::filesystem::remove(file);
        auto* sender = new Sender("blocks", "id", 0, file.string());
        BufferContext context(sender, socket, {});
        sender->sendConnect(false, "", "", 0, false, "", "");
        context.receive(packets::Connack(0, 0).serialize());
        for (unsigned id = 1; id <= 765; ++id) {
            sender->sendPublish("t", "data", 2, false);
        }
        context.receive(packets::Pubrec(255).serialize());
        context.receive(packets::Pubrec(510).serialize());
        context.receive(packets::Pubcomp(510).serialize());
    }
    {
        auto* sender = new Sender("restore", "id", 0, file.string());
        BufferContext context(sender, socket, {});
        sender->sendConnect(false, "", "", 0, false, "", "");
        context.receive(packets::Connack(0, 1).serialize());
        result.expectTrue(sender->sendSubscribe(filters).packetIdentifier == 510 && sender->sendUnsubscribe(names).packetIdentifier == 766,
                          "restore skips full blocks, retaining PUBREL and reusing only the completed slot");
    }
    std::filesystem::remove(file);

    {
        using Capture = tests::support::SemanticLogCapture;
        Capture capture("snodec-mqtt-submission");
        logger::Logger::setLogLevel(6);
        logger::LogManager::setGlobalLevel(logger::LogLevel::Trace);
        logger::LogManager::setFormat(logger::LogManager::Format::Json);
        logger::LogManager::freeze();

        FakeSocketConnection socket(3, "diagnostics");
        auto* sender = new Sender("sender", "id", 0, "");
        BufferContext wire(sender, socket, {});
        wire.receive(packets::Connack(0, 0).serialize());
        sender->sendPublish("room/value", "data", 1, true);
        wire.receive(packets::Puback(1).serialize());
        sender->sendPublish("room/other", "", 2, false);
        wire.receive(packets::Pubrec(2).serialize());
        wire.receive(packets::Pubrec(2).serialize());
        wire.receive(packets::Pubcomp(2).serialize());
        sender->sendSubscribe({{"room/+", 1}, {"other", 0}});
        wire.receive(packets::Suback(3, {1, 0x80}).serialize());
        sender->sendUnsubscribe({"room/+"});
        wire.receive(packets::Unsuback(4).serialize());

        sender->sendPublish("room/clear", "", 0, true);
        wire.receive(packets::Publish(0, "room/live", "fresh", 0, false, false).serialize());
        wire.receive(packets::Publish(42, "room/\nvalue", "retry", 1, true, true).serialize());

        for (const auto& packet : {packets::Puback(0).serialize(),
                                   packets::Pubrec(0).serialize(),
                                   packets::Pubcomp(0).serialize(),
                                   packets::Suback(0, {1}).serialize(),
                                   packets::Unsuback(0).serialize()}) {
            BufferContext invalid(new Sender("sender", "id", 0, ""), socket, {});
            invalid.receive(packets::Connack(0, 0).serialize());
            invalid.receive(packet);
            result.expectTrue(invalid.closed, "missing acknowledgement identifier closes the connection");
        }

        const auto records = capture.finish();
        const auto check = [&](std::string_view component, std::string_view message, std::string_view level, int count = 1) {
            result.expectTrue(Capture::count(records, component, "diagnostics", message) == count &&
                                  Capture::matchingIdentityAndLevel(records, component, "diagnostics", message, level),
                              std::string(message));
        };
        check("iot.mqtt", "PUBLISH send\n   Client: \"id\"", "debug", 3);
        check("iot.mqtt", "PUBLISH received\n   Client: \"id\"", "debug", 2);
        check("iot.mqtt",
              "PUBLISH send\n   Client: \"id\"\n    Topic: \"room/value\"\n      QoS: 1\n   Retain: true\n      DUP: false\nPacket ID: "
              "0x0001",
              "debug");
        check("iot.mqtt",
              "PUBLISH send\n   Client: \"id\"\n    Topic: \"room/other\"\n      QoS: 2\n   Retain: false\n      DUP: false\nPacket ID: "
              "0x0002",
              "debug");
        check("iot.mqtt",
              "PUBLISH received\n   Client: \"id\"\n    Topic: \"room/\\nvalue\"\n      QoS: 1\n   Retain: true\n      DUP: true\nPacket "
              "ID: 0x002a",
              "debug");
        for (const auto& record : records) {
            const auto message = record.value("message", "");
            if (message.starts_with("PUBLISH ") && message.find("QoS: 0") != std::string::npos) {
                result.expectTrue(message.find("Packet ID") == std::string::npos, "QoS 0 has no packet identifier");
            }
        }
        check("iot.mqtt",
              "PUBLISH send\n   Client: \"id\"\n    Topic: \"room/clear\"\n      QoS: 0\n   Retain: true\n      DUP: false",
              "debug");
        check("iot.mqtt",
              "PUBLISH received\n   Client: \"id\"\n    Topic: \"room/live\"\n      QoS: 0\n   Retain: false\n      DUP: false",
              "debug");
        check("iot.mqtt", "Message (4 bytes)", "trace");
        check("iot.mqtt", "Message (5 bytes)", "trace", 2);
        check("iot.mqtt", "PUBACK received: client=\"id\"\nPacket ID: 0x0001", "debug");
        check("iot.mqtt", "PUBREC received: client=\"id\"\nPacket ID: 0x0002", "debug", 2);
        check("iot.mqtt", "PUBREL send: client=\"id\"\nPacket ID: 0x0002", "debug", 2);
        check("iot.mqtt", "PUBCOMP received: client=\"id\"\nPacket ID: 0x0002", "debug");
        check("iot.mqtt", "PUBACK missing packet ID", "error");
        check("iot.mqtt", "PUBREC missing packet ID", "error");
        check("iot.mqtt", "PUBCOMP missing packet ID", "error");
        check("iot.mqtt.client", "SUBACK missing packet ID", "error");
        check("iot.mqtt.client", "UNSUBACK missing packet ID", "error");
        check("iot.mqtt.client", "SUBSCRIBE  Filter: \"room/+\"  QoS: 1  Packet ID: 0x0003", "info");
        check("iot.mqtt.client", "SUBSCRIBE  Filter: \"other\"  QoS: 0  Packet ID: 0x0003", "info");
        check("iot.mqtt.client", "SUBACK received\n   Packet ID: 0x0003\nReturn codes: 0x01 0x80", "debug");
        check("iot.mqtt.client", "UNSUBSCRIBE  Filter: \"room/+\"  Packet ID: 0x0004", "info");
        check("iot.mqtt.client", "UNSUBACK received  Packet ID: 0x0004", "debug");
    }
    return result.processResult();
}
