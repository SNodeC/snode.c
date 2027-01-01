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

#include "iot/mqtt/client/Mqtt.h"

#include "core/socket/stream/SocketConnection.h"
#include "iot/mqtt/MqttContext.h"
#include "iot/mqtt/SemanticLog.h"
#include "iot/mqtt/client/packets/Connack.h"
#include "iot/mqtt/client/packets/Pingresp.h"
#include "iot/mqtt/client/packets/Puback.h"
#include "iot/mqtt/client/packets/Pubcomp.h"
#include "iot/mqtt/client/packets/Publish.h"
#include "iot/mqtt/client/packets/Pubrec.h"
#include "iot/mqtt/client/packets/Pubrel.h"
#include "iot/mqtt/client/packets/Suback.h"
#include "iot/mqtt/client/packets/Unsuback.h"
#include "iot/mqtt/packets/Connect.h"
#include "iot/mqtt/packets/Disconnect.h"
#include "iot/mqtt/packets/Pingreq.h"
#include "iot/mqtt/packets/Subscribe.h"
#include "iot/mqtt/packets/Unsubscribe.h"

#include <algorithm>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/LogScopeOwner.h"
#include "log/Logger.h"

#include <cstddef>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <system_error>
#include <unistd.h>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt::client {
    namespace {
        logger::BoundaryLogger clientLog(const Mqtt& mqtt) {
            const iot::mqtt::MqttContext* context = mqtt.getMqttContext();
            if (context != nullptr) {
                const core::socket::stream::SocketConnection* connection = context->getSocketConnection();
                if (connection != nullptr) {
                    return logger::LogScopeOwner(logger::LogOrigin::Framework,
                                                 logger::LogBoundary::Connection,
                                                 "iot.mqtt.client",
                                                 connection->getInstanceName().empty()
                                                     ? std::nullopt
                                                     : std::optional<std::string>(connection->getInstanceName()),
                                                 logger::LogRole::Client,
                                                 std::to_string(connection->getConnectionId()))
                        .logger(logger::Logger::semanticSink());
                }
            }
            return iot::mqtt::semantic::mqttClientLog();
        }
    } // namespace

    Mqtt::Mqtt(const std::string& connectionName,
               const std::string& clientId,
               uint16_t keepAlive,
               const std::string& sessionStoreFileName,
               std::function<void()> onSessionStoreError)
        : Super(connectionName, clientId)
        , keepAlive(keepAlive)
        , sessionStoreFileName(sessionStoreFileName)
        , onSessionStoreError(std::move(onSessionStoreError)) {
    }

    void Mqtt::storeError(const char* operation) const {
        iot::mqtt::semantic::mqttClientLog().error()
            << connectionName << ": Cannot " << operation << " MQTT session store '" << sessionStoreFileName << "'";
        if (onSessionStoreError) {
            onSessionStoreError();
        }
    }

    bool Mqtt::restoreSession(bool resumed) {
        session.emplace();
        if (!sessionStoreFileName.empty()) {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(sessionStoreFileName, error);
            if (status.type() == std::filesystem::file_type::not_found) {
                if (resumed) {
                    session.reset();
                }
            } else if (!std::filesystem::is_regular_file(status)) {
                session.reset();
            } else {
                if (!cleanSession) {
                    std::ifstream input(sessionStoreFileName);
                    try {
                        session->fromJson(nlohmann::json::parse(input));
                        if (input.bad()) {
                            session.reset();
                        }
                    } catch (const nlohmann::json::exception&) {
                        session.reset();
                    }
                }
                if (session && !std::filesystem::remove(sessionStoreFileName, error)) {
                    session.reset();
                }
            }
        }
        return session.has_value();
    }

    Mqtt::~Mqtt() {
        pingTimer.cancel();
        if (session && !cleanSession && !sessionStoreFileName.empty()) {
            // The previous file was consumed on acceptance. Never truncate a replacement or follow a changed path.
            const auto data = session->toJson().dump();
            const int fd = ::open(sessionStoreFileName.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            bool saved = false;
            if (fd >= 0) {
                const auto written = ::write(fd, data.data(), data.size());
                saved = ::close(fd) == 0 && written >= 0 && static_cast<std::size_t>(written) == data.size();
                if (!saved) {
                    ::unlink(sessionStoreFileName.c_str());
                }
            }
            if (!saved) {
                storeError("save");
            }
        }
    }

    bool Mqtt::onSignal([[maybe_unused]] int sig) {
        return false;
    }

    iot::mqtt::ControlPacketDeserializer* Mqtt::createControlPacketDeserializer(iot::mqtt::FixedHeader& fixedHeader) const {
        iot::mqtt::ControlPacketDeserializer* currentPacket = nullptr; // NOLINT

        if (fixedHeader.getType() == MQTT_CONNACK) {
            // sessionActive and sessionWasRejected carry the CONNACK handshake state.
            if (!sessionActive && !sessionWasRejected) {
                currentPacket = new iot::mqtt::client::packets::Connack(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
            }
        } else if (sessionActive && Super::session != nullptr) {
            switch (fixedHeader.getType()) {
                case MQTT_PUBLISH:
                    currentPacket = new iot::mqtt::client::packets::Publish(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_PUBACK:
                    currentPacket = new iot::mqtt::client::packets::Puback(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_PUBREC:
                    currentPacket = new iot::mqtt::client::packets::Pubrec(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_PUBREL:
                    currentPacket = new iot::mqtt::client::packets::Pubrel(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_PUBCOMP:
                    currentPacket = new iot::mqtt::client::packets::Pubcomp(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_SUBACK:
                    currentPacket = new iot::mqtt::client::packets::Suback(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_UNSUBACK:
                    currentPacket = new iot::mqtt::client::packets::Unsuback(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                case MQTT_PINGRESP:
                    currentPacket = new iot::mqtt::client::packets::Pingresp(fixedHeader.getRemainingLength(), fixedHeader.getFlags());
                    break;
                default:
                    currentPacket = nullptr;
                    break;
            }
        }

        return currentPacket;
    }

    void Mqtt::deliverPacket(iot::mqtt::ControlPacketDeserializer* controlPacketDeserializer) {
        static_cast<iot::mqtt::client::ControlPacketDeserializer*>(controlPacketDeserializer)->deliverPacket(this); // NOLINT
    }

    void Mqtt::onConnack([[maybe_unused]] const mqtt::packets::Connack& connack) {
    }

    void Mqtt::onConnackRejected([[maybe_unused]] const mqtt::packets::Connack& connack) {
    }

    void Mqtt::onSuback([[maybe_unused]] const mqtt::packets::Suback& suback) {
    }

    void Mqtt::onUnsuback([[maybe_unused]] const mqtt::packets::Unsuback& unsuback) {
    }

    void Mqtt::onPingresp([[maybe_unused]] const mqtt::packets::Pingresp& pingresp) {
    }

    void Mqtt::_onConnack(const iot::mqtt::client::packets::Connack& connack) {
        const auto log = clientLog(*this);
        (connack.getReturnCode() == MQTT_CONNACK_ACCEPT ? log.info() : log.error())
            << "CONNACK " << (connack.getReturnCode() == MQTT_CONNACK_ACCEPT ? "accepted" : "refused")
            << "\n    Return code: " << static_cast<unsigned>(connack.getReturnCode())
            << "\nSession present: " << connack.getSessionPresent() << "\n      Ack flags: 0x" << std::hex << std::setfill('0')
            << std::setw(2) << static_cast<unsigned>(connack.getAcknowledgeFlags());

        if (connack.getReturnCode() != MQTT_CONNACK_ACCEPT) {
            sessionRejected();
            onConnackRejected(connack);
        } else if (!restoreSession(connack.getSessionPresent())) {
            sessionRejected();
            storeError("restore");
            mqttContext->close();
        } else {
            initSession(&*session, keepAlive);
            sessionEstablished(connack.getSessionPresent());

            if (keepAlive > 0) {
                pingTimer = core::timer::Timer::intervalTimer(
                    [this]() {
                        sendPingreq();
                    },
                    keepAlive);
            }

            onConnack(connack);
        }
    }

    void Mqtt::_onPublish(const iot::mqtt::client::packets::Publish& publish) {
        if (Super::_onPublish(publish)) {
            distributePublish(publish);
        }
    }

    void Mqtt::_onSuback(const iot::mqtt::client::packets::Suback& suback) {
        const auto log = clientLog(*this);
        const auto id = suback.getPacketIdentifier();
        if (id == 0) {
            log.error() << "SUBACK missing packet ID";
            mqttContext->close();
        } else {
            const auto& codes = suback.getReturnCodes();
            if (log.enabled(logger::LogLevel::Debug)) {
                auto record = log.debug();
                record << "SUBACK received\n   Packet ID: 0x" << std::hex << std::setfill('0') << std::setw(4) << id << "\nReturn codes:";
                for (const uint8_t code : codes) {
                    record << " 0x" << std::setw(2) << static_cast<unsigned>(code);
                }
            }

            if (auto it = subscriptions.find(id); it != subscriptions.end() && it->second != 0) {
                if (codes.size() != it->second || !std::ranges::all_of(codes, [](uint8_t code) {
                        return code <= 2 || code == 0x80;
                    })) {
                    log.error() << "Invalid SUBACK for packet ID " << id << ": expected " << it->second << " valid results, received "
                                << codes.size();
                    mqttContext->close();
                } else {
                    subscriptions.erase(it);
                    released(id);
                    onSuback(suback);
                }
            }
        }
    }

    void Mqtt::_onUnsuback(const iot::mqtt::client::packets::Unsuback& unsuback) {
        const auto log = clientLog(*this);
        const auto id = unsuback.getPacketIdentifier();
        if (id == 0) {
            log.error() << "UNSUBACK missing packet ID";
            mqttContext->close();
        } else {
            log.debug() << "UNSUBACK received  Packet ID: 0x" << std::hex << std::setfill('0') << std::setw(4) << id << std::dec;

            if (auto it = subscriptions.find(id); it != subscriptions.end() && it->second == 0) {
                subscriptions.erase(it);
                released(id);
                onUnsuback(unsuback);
            }
        }
    }

    void Mqtt::_onPingresp(const iot::mqtt::client::packets::Pingresp& pingresp) {
        onPingresp(pingresp);
    }

    void Mqtt::distributePublish(const iot::mqtt::packets::Publish& publish) {
        onPublish(publish);
    }

    void Mqtt::sendConnect(bool cleanSession,
                           const std::string& willTopic,
                           const std::string& willMessage,
                           uint8_t willQoS,
                           bool willRetain,
                           const std::string& username,
                           const std::string& password,
                           bool loopPrevention) const { // Client
        const bool invalidWill = willTopic.empty() ? !willMessage.empty() : willQoS > 2;
        if (invalidWill || (!password.empty() && username.empty())) {
            clientLog(*this).error() << "Invalid CONNECT will or credentials";
            mqttContext->close();
        } else {
            clientLog(*this).info() << "CONNECT send: client=" << clientId;

            this->cleanSession = cleanSession;
            send(iot::mqtt::packets::Connect(
                clientId, keepAlive, cleanSession, willTopic, willMessage, willQoS, willRetain, username, password, loopPrevention));
        }
    }

    Mqtt::Submission Mqtt::sendSubscribe(const std::list<Topic>& topics) const {
        std::size_t length = 2;
        const bool valid = !topics.empty() && std::ranges::all_of(topics, [&length](const Topic& topic) {
            length += topic.getName().size() + 3;
            return topic.getQoS() <= 2 && isValidTopicFilter(topic.getName()) && length <= 268435455;
        });
        auto result = prepare(valid);
        if (result.status == Submission::Status::Pending) {
            const auto log = clientLog(*this);
            for (const Topic& topic : topics) {
                log.info() << "SUBSCRIBE  Filter: " << nlohmann::json(topic.getName()) << "  QoS: " << static_cast<unsigned>(topic.getQoS())
                           << "  Packet ID: 0x" << std::hex << std::setfill('0') << std::setw(4) << result.packetIdentifier;
            }

            if (send(iot::mqtt::packets::Subscribe(result.packetIdentifier, topics))) {
                ++blockCount(result.packetIdentifier);
                subscriptions.emplace(result.packetIdentifier, topics.size());
            } else {
                result = {Submission::Status::Rejected};
            }
        }
        return result;
    }

    Mqtt::Submission Mqtt::sendUnsubscribe(const std::list<std::string>& topics) const {
        std::size_t length = 2;
        const bool valid = !topics.empty() && std::ranges::all_of(topics, [&length](const std::string& topic) {
            length += topic.size() + 2;
            return isValidTopicFilter(topic) && length <= 268435455;
        });
        auto result = prepare(valid);
        if (result.status == Submission::Status::Pending) {
            const auto log = clientLog(*this);
            for (const std::string& topic : topics) {
                log.info() << "UNSUBSCRIBE  Filter: " << nlohmann::json(topic) << "  Packet ID: 0x" << std::hex << std::setfill('0')
                           << std::setw(4) << result.packetIdentifier;
            }

            if (send(iot::mqtt::packets::Unsubscribe(result.packetIdentifier, topics))) {
                ++blockCount(result.packetIdentifier);
                subscriptions.emplace(result.packetIdentifier, 0);
            } else {
                result = {Submission::Status::Rejected};
            }
        }
        return result;
    }

    void Mqtt::sendPingreq() const { // Client
        send(iot::mqtt::packets::Pingreq());
    }

    void Mqtt::sendDisconnect() const { // Client
        Super::session = nullptr;
        send(iot::mqtt::packets::Disconnect());

        mqttContext->end();
    }

} // namespace iot::mqtt::client
