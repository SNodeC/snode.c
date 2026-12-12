/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "Session.h"

#include "iot/mqtt/detail/MessageJson.h"
#include "iot/mqtt/types/String.h"
#include "utils/base64.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt {

    namespace detail {
        static std::string encodePayload(const std::string& payload) {
            return base64::base64_encode(reinterpret_cast<const unsigned char*>(payload.data()), payload.size());
        }

        nlohmann::json messageJson(const std::string& payload) {
            nlohmann::json message;
            if (types::String::isValidUtf8(payload)) {
                message = payload;
            } else {
                message["base64"] = encodePayload(payload);
            }
            return message;
        }

        std::string readMessage(const nlohmann::json& message) {
            std::string payload;
            if (message.is_object()) {
                const auto& encoded = message.at("base64").get_ref<const std::string&>();
                payload = base64::base64_decode(encoded);
                if (encodePayload(payload) != encoded) {
                    throw nlohmann::json::type_error::create(302, "Invalid stored MQTT payload", &message);
                }
            } else {
                payload = message.get<std::string>();
            }
            return payload;
        }
    } // namespace detail

    Session::Session(const nlohmann::json& json) {
        fromJson(json);
    }

    namespace {
        nlohmann::json publishJson(const packets::Publish& publish) {
            return {{"packet_identifier", publish.getPacketIdentifier()},
                    {"topic", publish.getTopic()},
                    {"message", detail::messageJson(publish.getMessage())},
                    {"dup", publish.getDup()},
                    {"qos", publish.getQoS()},
                    {"retain", publish.getRetain()}};
        }

        packets::Publish readPublish(const nlohmann::json& entry) {
            return {entry.at("packet_identifier"),
                    entry.at("topic"),
                    detail::readMessage(entry.at("message")),
                    entry.at("qos"),
                    entry.at("dup"),
                    entry.at("retain")};
        }
    } // namespace

    nlohmann::json Session::toJson() const {
        nlohmann::json json;
        for (const auto& [id, outgoing] : outgoingPublishMap) {
            auto entry = publishJson(outgoing.publish);
            entry["sequence"] = outgoing.sequence;
            json["publish_map"].push_back(std::move(entry));
        }
        for (const auto& [id, sequence] : pubrelSequence) {
            json["pubrel_map"].push_back({{"packet_identifier", id}, {"sequence", sequence}});
        }
        for (const auto& [id, publish] : incomingPublishMap) {
            json["incoming_publish_map"].push_back(publishJson(publish));
        }
        return json;
    }

    void Session::fromJson(const nlohmann::json& json) {
        for (const auto key : {"publish_map", "pubrel_map"}) {
            if (json.contains(key)) {
                for (const auto& entry : json.at(key)) {
                    if (entry.contains("sequence")) {
                        nextSequence = std::max(nextSequence, entry.at("sequence").get<uint64_t>() + 1);
                    }
                }
            }
        }
        const auto sequenceOf = [this](const nlohmann::json& entry) {
            return entry.contains("sequence") ? entry.at("sequence").get<uint64_t>() : nextSequence++;
        };
        const auto available = [this](const nlohmann::json& id) {
            return id.is_number_integer() && id > 0 && id <= UINT16_MAX && !outgoingPublishMap.contains(id.get<uint16_t>()) &&
                   !pubrelSequence.contains(id.get<uint16_t>());
        };
        if (json.contains("publish_map")) {
            for (const auto& entry : json.at("publish_map")) {
                if (entry.contains("packet_identifier") && available(entry.at("packet_identifier"))) {
                    outgoingPublishMap.try_emplace(entry.at("packet_identifier"), sequenceOf(entry), readPublish(entry));
                }
            }
        }
        if (json.contains("pubrel_map")) {
            for (const auto& entry : json.at("pubrel_map")) {
                if (available(entry.at("packet_identifier"))) {
                    pubrelSequence.emplace(entry.at("packet_identifier"), sequenceOf(entry));
                }
            }
        } else if (json.contains("pubrel_packetidentifier_set")) {
            for (const auto& id : json.at("pubrel_packetidentifier_set")) {
                if (available(id)) {
                    pubrelSequence.emplace(id, nextSequence++);
                }
            }
        }
        if (json.contains("incoming_publish_map")) {
            for (const auto& entry : json.at("incoming_publish_map")) {
                if (entry.contains("packet_identifier")) {
                    incomingPublishMap.emplace(entry.at("packet_identifier"), readPublish(entry));
                }
            }
        }
    }

    void Session::clear() {
        outgoingPublishMap.clear();
        pubrelSequence.clear();
        nextSequence = 0;
        incomingPublishMap.clear();
    }

} // namespace iot::mqtt
