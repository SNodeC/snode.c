// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>
#include "MqttTestConnection.h"
#include "iot/mqtt/Session.h"
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "tests/support/TestResult.h"

#include <compare>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <memory>
// IWYU pragma: no_include <nlohmann/json_fwd.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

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
    const std::string binary = std::string(65535, '\0') + "\xff\x80";
    broker->publish("origin", "topic", binary, 1, false);
    resumed.receive(packets::Publish(2, "topic", binary, 2, false, false).serialize());
    auto* session = broker->renewSession("subscriber", nullptr);
    broker->publish("origin", "topic", binary, 1, false);
    try {
        const auto saved = nlohmann::json::parse(session->toJson().dump());
        auto restored = std::make_shared<server::broker::Broker>(2, "");
        auto* loaded = restored->newSession("subscriber", nullptr);
        loaded->fromJson(saved);
        BufferContext replay(new server::Mqtt("replay", restored), socket, connectPacket("subscriber", false));
        replay.process();
        auto bytes = packets::Connack(0, 1).serialize();
        for (const auto& packet : {packets::Publish(1, "topic", "queued", 1, true, false),
                                   packets::Publish(2, "topic", binary, 1, true, false),
                                   packets::Publish(3, "topic", binary, 1, false, false)}) {
            const auto wire = packet.serialize();
            bytes.insert(bytes.end(), wire.begin(), wire.end());
        }
        result.expectTrue(replay.output == bytes, "JSON round trip preserves binary in-flight and offline payloads and identifiers");
        result.expectTrue(loaded->toJson().at("incoming_publish_map") == saved.at("incoming_publish_map"),
                          "inbound QoS 2 survives with the same numeric identifier");
        const auto text = std::string(65537, '\0');
        const server::broker::Message message("origin", "topic", text, 1, false);
        result.expectTrue(message.toJson().at("message") == text, "JSON-compatible payloads retain the original string representation");
    } catch (const nlohmann::json::exception& error) {
        result.expectTrue(false, error.what());
    }
    server::broker::Message invalid;
    bool rejected = false;
    try {
        invalid.fromJson({{"origin_client_id", ""}, {"topic", "topic"}, {"qos", 1}, {"message", {{"base64", "AA=!"}}}});
    } catch (const nlohmann::json::type_error&) {
        rejected = true;
    }
    result.expectTrue(rejected, "corrupt base64 cannot silently become a shorter payload");
    using Json = nlohmann::json;
    const Json entry = {{"packet_identifier", 42}, {"topic", "test"}, {"qos", 2}, {"message", "old"}, {"dup", true}, {"retain", false}};
    const Json original = {{"publish_map", {entry}}, {"incoming_publish_map", {entry}}, {"pubrel_packetidentifier_set", {1}}};
    Session previous(original);
    result.expectTrue(previous.toJson()["publish_map"][0]["message"] == "old" &&
                          previous.toJson()["pubrel_map"][0]["packet_identifier"] == 1,
                      "read previous string and PUBREL records");
    const auto rejects = [&](Json bad) {
        bool failed = false;
        try {
            Session restored(bad);
        } catch (const Json::exception&) {
            failed = true;
        }
        result.expectTrue(failed, "reject malformed session " + bad.dump());
    };
    for (const auto* key : {"incoming_publish_map", "publish_map"}) {
        for (const Json& value : Json::array({-1, 0, 65536, 1.5, "17"})) {
            auto bad = original;
            bad[key][0]["packet_identifier"] = value;
            rejects(bad);
        }
        for (const Json& value : Json::array({nullptr, 3, Json::array(), {{"base64", "QQ=="}, {"unknown", 1}}, {{"base64", "AB=="}}})) {
            auto bad = original;
            bad[key][0]["message"] = value;
            rejects(bad);
        }
        auto bad = original;
        bad[key].push_back(entry);
        rejects(bad);
        bad[key] = Json::object();
        rejects(bad);
        bad[key] = Json::array({entry});
        bad[key][0]["qos"] = 258;
        rejects(bad);
    }
    auto bad = original;
    bad["pubrel_packetidentifier_set"] = {42};
    rejects(bad);
    bad = original;
    bad["incoming_publish_map"][0]["qos"] = 1;
    rejects(bad);
    bad = original;
    bad["publish_map"][0]["sequence"] = -1;
    rejects(bad);
    for (const auto& data : {std::string(), std::string("abc\0def", 7), binary}) {
        auto record = entry;
        record["message"] = server::broker::Message("source", "test", data, 2, false).toJson().at("message");
        Session roundTrip(Json::parse(Json({{"publish_map", {record}}}).dump()));
        result.expectTrue(roundTrip.toJson()["publish_map"][0]["message"] == record["message"], "empty, NUL and binary records");
    }
    bad = original;
    bad["pubrel_map"] = {{{"packet_identifier", 3}, {"sequence", 0}}};
    rejects(bad);
    bad.erase("pubrel_packetidentifier_set");
    result.expectTrue(Session(bad).toJson()["publish_map"][0]["sequence"] > 0, "missing order follows explicit PUBREL zero");
    bad["publish_map"][0]["sequence"] = 0;
    rejects(bad);
    const auto file = std::filesystem::temp_directory_path() / ("mqtt-store-" + std::to_string(getpid()));
    {
        server::broker::Broker writer(2, file.string());
        writer.newSession("offline", nullptr);
        writer.subscribe("offline", "store", 2);
        writer.publish("origin", "store", binary, 2, true);
    }
    {
        server::broker::Broker reader(2, file.string());
        const auto retained = reader.getRetainTree();
        result.expectTrue(retained.size() == 1 && retained.front().second.first == binary && reader.hasSession("offline"),
                          "restore retained bytes and offline session from file");
    }
    for (const auto& corrupt : {std::string("{"), std::string(R"({"session_store":{"bad":{"message_queue":[{}]}}})")}) {
        std::ofstream(file) << corrupt;
        server::broker::Broker reader(2, file.string());
        result.expectTrue(!reader.hasSession("bad") && reader.getRetainTree().empty(), "corrupt file starts empty");
    }
    std::filesystem::remove(file);
    return result.processResult();
}
