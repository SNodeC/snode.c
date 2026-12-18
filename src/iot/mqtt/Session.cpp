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

// IWYU pragma: no_include <nlohmann/detail/iterators/iteration_proxy.hpp>
// IWYU pragma: no_include <nlohmann/detail/iterators/iter_impl.hpp>
// IWYU pragma: no_include <nlohmann/detail/json_ref.hpp>
#include "Session.h"

#include "iot/mqtt/Topic.h"
#include "iot/mqtt/detail/MessageJson.h"
#include "utils/base64.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <compare>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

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
                if (message.size() != 1 || encodePayload(payload) != encoded) {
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

        void require(bool valid, const nlohmann::json& entry) {
            if (!valid) {
                throw nlohmann::json::type_error::create(302, "Invalid stored MQTT transaction", &entry);
            }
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
        using Json = nlohmann::json;
        require(json.is_null() || json.is_object(), json);
        require(!json.contains("pubrel_map") || !json.contains("pubrel_packetidentifier_set"), json);

        Session restored;
        // Map nodes keep stable addresses. Rank explicit sequence numbers first and unnumbered legacy entries in file order.
        std::map<std::pair<bool, uint64_t>, uint64_t*> sequences;
        for (const auto& [key, entries] : json.items()) {
            const bool incoming = key == "incoming_publish_map";
            const bool legacy = key == "pubrel_packetidentifier_set";
            if (incoming || legacy || key == "publish_map" || key == "pubrel_map") {
                for (const auto& entry : entries.get_ref<const Json::array_t&>()) {
                    const auto& id = legacy ? entry : entry.at("packet_identifier");
                    require(id.is_number_integer() && id > 0 && id <= UINT16_MAX, entry);
                    const auto pid = id.get<uint16_t>();
                    uint64_t* sequence = nullptr;
                    if (!incoming) {
                        require(!restored.outgoingPublishMap.contains(pid) && !restored.pubrelSequence.contains(pid), entry);
                    }
                    if (legacy || key == "pubrel_map") {
                        sequence = &restored.pubrelSequence[pid];
                    } else {
                        const auto& qos = entry.at("qos");
                        const auto& topic = entry.at("topic").get_ref<const std::string&>();
                        require(qos.is_number_integer() && qos >= (incoming ? 2 : 1) && qos <= 2 && isValidTopicName(topic), entry);
                        packets::Publish publish(
                            pid, topic, detail::readMessage(entry.at("message")), qos, entry.at("dup"), entry.at("retain"));
                        if (incoming) {
                            require(restored.incomingPublishMap.emplace(pid, publish).second, entry);
                        } else {
                            sequence = &restored.outgoingPublishMap.try_emplace(pid, 0, publish).first->second.sequence;
                        }
                    }
                    if (sequence != nullptr) {
                        const auto order = entry.find("sequence");
                        const bool implicit = order == entry.end();
                        require(implicit || order->is_number_unsigned() || (order->is_number_integer() && order->get<int64_t>() >= 0),
                                entry);
                        const auto rank = std::make_pair(implicit, implicit ? sequences.size() : order->get<uint64_t>());
                        require(sequences.emplace(rank, sequence).second, entry);
                    }
                }
            } else {
                // Older stores included completed incoming identifiers, which are no longer retained.
                require(key == "pubcomp_packetidentifier_set", entries);
            }
        }
        for (const auto& entry : sequences) {
            *entry.second = restored.nextSequence++;
        }
        outgoingPublishMap.swap(restored.outgoingPublishMap);
        incomingPublishMap.swap(restored.incomingPublishMap);
        pubrelSequence.swap(restored.pubrelSequence);
        nextSequence = restored.nextSequence;
    }

    void Session::clear() {
        outgoingPublishMap.clear();
        pubrelSequence.clear();
        nextSequence = 0;
        incomingPublishMap.clear();
    }

} // namespace iot::mqtt
