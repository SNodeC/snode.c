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

#include "iot/mqtt/server/broker/Session.h"

#include "iot/mqtt/SemanticLog.h"
#include "iot/mqtt/server/Mqtt.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <deque>
#include <iterator>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <vector>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt::server::broker {

    Session::Session() = default;

    Session::Session(iot::mqtt::server::Mqtt* mqtt)
        : mqtt(mqtt) {
    }

    const logger::BoundaryLogger& Session::log() const {
        const unsigned long generation = logger::LogManager::generation();
        if (!log_ || logGeneration_ != generation) {
            logGeneration_ = generation;
            log_.emplace(iot::mqtt::semantic::mqttSessionLog());
        }
        return *log_;
    }

    bool Session::sendPublish(Message& message, uint8_t qoS, bool retain) {
        bool accepted = true;
        const auto& log = this->log();
        const uint8_t effectiveQoS = std::min(message.getQoS(), qoS);

        if (isActive()) {
            log.debug() << "ClientId: " << mqtt->getClientId() << "\nOriginClientId: " << message.getOriginClientId();

            if (mqtt->getReflect() || mqtt->getClientId() != message.getOriginClientId()) {
                const bool effectiveRetain = retain || (!mqtt->getReflect() && message.getOriginRetain());
                const auto result = mqtt->sendPublish(message.getTopic(), message.getMessage(), effectiveQoS, effectiveRetain);
                using Status = iot::mqtt::Mqtt::Submission::Status;
                accepted = result.status == Status::Submitted || result.status == Status::Pending;

                if (!accepted) {
                    log.error() << "PUBLISH refused for " << mqtt->getClientId()
                                << ", submission status=" << static_cast<int>(result.status);
                } else if (log.enabled(logger::LogLevel::Info)) {
                    std::ostringstream delivery;
                    delivery << "PUBLISH submitted";
                    semantic::publishFields(
                        delivery, mqtt->getClientId(), message.getTopic(), effectiveQoS, effectiveRetain, false, result.packetIdentifier);
                    delivery << "\n  Payload";
                    log.hexDump(logger::LogLevel::Info, delivery.view(), message.getMessage());
                }
            } else {
                log.info() << "Suppress PUBLISH to origin\n    Topic: " << nlohmann::json(message.getTopic());
            }
        } else if (effectiveQoS > 0) {
            messageQueue.emplace_back(message);
            messageQueue.back().setQoS(effectiveQoS);
            log.info() << "PUBLISH queued\n    Topic: " << nlohmann::json(message.getTopic())
                       << "\n      QoS: " << static_cast<unsigned>(effectiveQoS);
        } else {
            log.info() << "Drop QoS0 message for inactive session\n    Topic: " << nlohmann::json(message.getTopic());
        }

        return accepted;
    }

    void Session::publishQueued() {
        const auto queued = messageQueue.size();
        while (isActive() && !messageQueue.empty() && sendPublish(messageQueue.front(), messageQueue.front().getQoS(), false)) {
            messageQueue.pop_front();
        }
        log().info() << "PUBLISH queue processed  Initial: " << queued << "  Remaining: " << messageQueue.size();
    }

    Session* Session::renew(iot::mqtt::server::Mqtt* mqtt) {
        this->mqtt = mqtt;

        return this;
    }

    void Session::retain() {
        this->mqtt = nullptr;
    }

    iot::mqtt::server::Mqtt* Session::getOwner() const {
        return mqtt;
    }

    bool Session::isActive() const {
        return mqtt != nullptr;
    }

    bool Session::isOwnedBy(const iot::mqtt::server::Mqtt* mqtt) const {
        return this->mqtt == mqtt;
    }

    nlohmann::json Session::toJson() const {
        nlohmann::json json = iot::mqtt::Session::toJson();

        std::transform(messageQueue.begin(), messageQueue.end(), std::back_inserter(json["message_queue"]), [](const Message& message) {
            return message.toJson();
        });

        return json;
    }

    void Session::fromJson(nlohmann::json json) {
        std::deque<Message> queued;
        const auto& entries = json.at("message_queue");
        if (!entries.is_null()) {
            for (const auto& entry : entries.get_ref<const nlohmann::json::array_t&>()) {
                queued.emplace_back().fromJson(entry);
            }
        }
        json.erase("message_queue");
        iot::mqtt::Session::fromJson(json);
        messageQueue.swap(queued);
    }

} // namespace iot::mqtt::server::broker
