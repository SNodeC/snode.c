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

#include "Mqtt.h"

#include "MqttContext.h"
#include "core/socket/stream/SocketConnection.h"
#include "iot/mqtt/ControlPacketDeserializer.h"
#include "iot/mqtt/SemanticLog.h"
#include "iot/mqtt/Session.h"
#include "iot/mqtt/Topic.h"
#include "iot/mqtt/packets/Puback.h"
#include "iot/mqtt/packets/Pubcomp.h"
#include "iot/mqtt/packets/Publish.h"
#include "iot/mqtt/packets/Pubrec.h"
#include "iot/mqtt/packets/Pubrel.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/Logger.h"
#include "utils/hexdump.h"

#include <algorithm>
#include <functional>
#include <iomanip>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt {
    namespace {
        template <typename Map, typename Sequence>
        std::vector<const typename Map::value_type*> inSequence(const Map& entries, Sequence sequence) {
            std::vector<const typename Map::value_type*> ordered;
            ordered.reserve(entries.size());
            for (const auto& entry : entries) {
                ordered.push_back(&entry);
            }
            std::ranges::sort(ordered, {}, [sequence](const auto* entry) {
                return sequence(entry->second);
            });
            return ordered;
        }
    } // namespace

    Mqtt::Mqtt(const std::string& connectionName)
        : connectionName(connectionName) {
    }

    Mqtt::Mqtt(const std::string& connectionName, const std::string& clientId)
        : connectionName(connectionName)
        , clientId(clientId) {
    }

    // Cached trace logger usage remains available for ordinary trace messages: log().trace().
    const logger::BoundaryLogger& Mqtt::log() const {
        const unsigned long generation = logger::LogManager::generation();
        if (!log_ || logGeneration_ != generation) {
            logGeneration_ = generation;
            if (mqttContext != nullptr && mqttContext->getSocketConnection() != nullptr) {
                log_.emplace(iot::mqtt::semantic::mqttLog(*mqttContext->getSocketConnection()));
            } else {
                log_.emplace(iot::mqtt::semantic::mqttLog());
            }
        }
        return *log_;
    }

    Mqtt::~Mqtt() {
        if (controlPacketDeserializer != nullptr) {
            delete controlPacketDeserializer;
            controlPacketDeserializer = nullptr;
        }

        keepAliveTimer.cancel();
    }

    void Mqtt::setMqttContext(MqttContext* mqttContext) {
        this->mqttContext = mqttContext;
        log_.reset();
    }

    void Mqtt::setMaximumRemainingLength(uint32_t bytes) {
        maximumRemainingLength = bytes;
    }

    const MqttContext* Mqtt::getMqttContext() const {
        return mqttContext;
    }

    void Mqtt::onConnected() {
        if (!protocolStarted) {
            sessionWasRejected = false;
            protocolStarted = true;
            log().info() << "mqtt protocol started";
        }
    }

    std::size_t Mqtt::onReceivedFromPeer() {
        std::size_t consumed = 0;

        switch (state) {
            case 0:
                consumed = fixedHeader.deserialize(mqttContext);

                if (fixedHeader.isError()) {
                    log().warn() << "Invalid MQTT fixed header, closing connection";
                    mqttContext->close();
                    break;
                }
                if (!fixedHeader.isComplete()) {
                    break;
                }
                printFixedHeader(fixedHeader);
                if (maximumRemainingLength != 0 && fixedHeader.getRemainingLength() > maximumRemainingLength) {
                    log().warn() << "Packet too large: remaining bytes=" << fixedHeader.getRemainingLength()
                                 << " limit=" << maximumRemainingLength;
                    mqttContext->closePacketTooLarge();
                    break;
                }

                controlPacketDeserializer = createControlPacketDeserializer(fixedHeader);

                fixedHeader.reset();

                if (controlPacketDeserializer == nullptr) {
                    log().warn() << "Unexpected packet type, closing connection";

                    mqttContext->close();
                    break;
                }
                if (controlPacketDeserializer->isError()) {
                    log().warn() << "Invalid fixed header, closing connection";

                    delete controlPacketDeserializer;
                    controlPacketDeserializer = nullptr;

                    mqttContext->close();
                    break;
                }

                state++;

                [[fallthrough]];
            case 1:
                consumed += controlPacketDeserializer->deserialize(mqttContext);

                if (controlPacketDeserializer->isError()) {
                    log().warn() << "Malformed control packet, closing connection";
                    mqttContext->close();

                    delete controlPacketDeserializer;
                    controlPacketDeserializer = nullptr;

                    state = 0;
                } else if (controlPacketDeserializer->isComplete()) {
                    deliverPacket(controlPacketDeserializer);

                    delete controlPacketDeserializer;
                    controlPacketDeserializer = nullptr;

                    state = 0;

                    keepAliveTimer.restart();
                }

                break;
        }

        return consumed;
    }

    void Mqtt::onDisconnected() {
        if (sessionActive) {
            log().info() << "mqtt session ended: client=" << clientId;
            sessionActive = false;
        }
        if (protocolStarted) {
            log().info() << "mqtt protocol stopped";
            protocolStarted = false;
        }
    }

    const std::string& Mqtt::getConnectionName() const {
        return connectionName;
    }

    void Mqtt::initSession(Session* session, utils::Timeval keepAlive) {
        this->session = session;
        subscriptions.clear();
        occupied.fill(0);

        for (const auto* entry : inSequence(session->outgoingPublishMap, [](const auto& outgoing) {
                 return outgoing.sequence;
             })) {
            ++blockCount(entry->first);
            send(entry->second.publish);
        }
        for (const auto* entry : inSequence(session->pubrelSequence, std::identity{})) {
            log().debug() << "PUBREL Resend";
            ++blockCount(entry->first);
            sendPubrel(entry->first);
        }

        if (keepAlive > 0) {
            keepAlive *= 1.5;

            log().info() << "Keep alive initialized with: " << keepAlive;

            keepAliveTimer = core::timer::Timer::singleshotTimer(
                [this, keepAlive]() {
                    log().error() << "Keep-alive timer expired. Interval was: " << keepAlive;
                    mqttContext->close();
                },
                keepAlive);
        }

        mqttContext->getSocketConnection()->setTimeout(0);
    }

    void Mqtt::sessionEstablished(bool resumed) {
        if (!sessionActive && !sessionWasRejected) {
            if (!resumed) {
                // A new peer session can reuse incoming identifiers. Our own sender obligations survive (MQTT 4.4).
                session->incomingPublishMap.clear();
            }
            sessionActive = true;
            log().info() << (resumed ? "mqtt session resumed: client=" : "mqtt session established: client=") << clientId;
        }
    }

    void Mqtt::sessionRejected(const std::string& rejectedClientId) {
        if (!sessionActive && !sessionWasRejected) {
            sessionWasRejected = true;
            log().debug() << "mqtt session rejected: client=" << (rejectedClientId.empty() ? clientId : rejectedClientId);
        }
    }

    bool Mqtt::send(const ControlPacket& controlPacket) const {
        printPacket(controlPacket, "send");

        const auto data = controlPacket.serialize();
        log().hexDump(logger::LogLevel::Trace, "Send data (full message)", std::as_bytes(std::span(data)));

        return mqttContext->send(data.data(), data.size());
    }

    Mqtt::Submission Mqtt::sendPublish(const std::string& topic, const std::string& message, uint8_t qoS, bool retain) const {
        auto result = prepare(qoS <= 2 && isValidTopicName(topic) && message.size() <= 268435455U - topic.size() - (qoS ? 4 : 2), qoS != 0);
        if (result.status == Submission::Status::Submitted || result.status == Submission::Status::Pending) {
            const auto id = result.packetIdentifier;
            if (!send(packets::Publish(id, topic, message, qoS, false, retain))) {
                result = {Submission::Status::Rejected};
            } else {
                log().hexDump(logger::LogLevel::Trace, "Message", message);

                if (id != 0) {
                    ++blockCount(id);
                    session->outgoingPublishMap.try_emplace(
                        id, session->nextSequence++, packets::Publish(id, topic, message, qoS, true, retain));
                }
            }
        }
        return result;
    }

    void Mqtt::sendPuback(uint16_t packetIdentifier) const { // Server & Client
        send(iot::mqtt::packets::Puback(packetIdentifier));
    }

    void Mqtt::sendPubrec(uint16_t packetIdentifier) const { // Server & Client
        send(iot::mqtt::packets::Pubrec(packetIdentifier));
    }

    void Mqtt::sendPubrel(uint16_t packetIdentifier) const { // Server & Client
        send(iot::mqtt::packets::Pubrel(packetIdentifier));
    }

    void Mqtt::sendPubcomp(uint16_t packetIdentifier) const { // Server & Client
        send(iot::mqtt::packets::Pubcomp(packetIdentifier));
    }

    void Mqtt::onPublish([[maybe_unused]] const packets::Publish& publish) {
    }

    void Mqtt::onPuback([[maybe_unused]] const iot::mqtt::packets::Puback& puback) {
    }

    void Mqtt::onPubrec([[maybe_unused]] const iot::mqtt::packets::Pubrec& pubrec) {
    }

    void Mqtt::onPubrel([[maybe_unused]] const iot::mqtt::packets::Pubrel& pubrel) {
    }

    void Mqtt::onPubcomp([[maybe_unused]] const iot::mqtt::packets::Pubcomp& pubcomp) {
    }

    bool Mqtt::_onPublish(const iot::mqtt::packets::Publish& publish) {
        bool deliver = true;

        if (log().enabled(logger::LogLevel::Trace)) {
            log().hexDump(logger::LogLevel::Trace, "Message", publish.getMessage());
        }

        if (publish.getQoS() > 2) {
            log().error() << "PUBLISH invalid QoS: " << static_cast<unsigned>(publish.getQoS());
            mqttContext->close();
            deliver = false;
        } else if (publish.getPacketIdentifier() == 0 && publish.getQoS() > 0) {
            log().error() << "PUBLISH missing packet ID for QoS > 0";
            mqttContext->close();
            deliver = false;
        } else if (publish.getQoS() == 0 && publish.getDup()) {
            log().error() << "Received QoS == 0 but dup is set";
            mqttContext->close();
            deliver = false;
        } else {
            switch (publish.getQoS()) {
                case 1:
                    sendPuback(publish.getPacketIdentifier());

                    break;
                case 2:
                    sendPubrec(publish.getPacketIdentifier());

                    deliver = false;

                    session->incomingPublishMap.try_emplace(publish.getPacketIdentifier(), publish);

                    break;
            }
        }

        return deliver;
    }

    void Mqtt::_onPuback(const packets::Puback& puback) {
        const auto id = puback.getPacketIdentifier();
        if (id == 0) {
            log().error() << "PUBACK missing packet ID";
            mqttContext->close();
        } else {
            if (auto it = session->outgoingPublishMap.find(id);
                it != session->outgoingPublishMap.end() && it->second.publish.getQoS() == 1) {
                session->outgoingPublishMap.erase(it);
                released(id);
                onPuback(puback);
            }
        }
    }

    void Mqtt::_onPubrec(const packets::Pubrec& pubrec) {
        const auto id = pubrec.getPacketIdentifier();
        if (id == 0) {
            log().error() << "PUBREC missing packet ID";
            mqttContext->close();
        } else {
            if (session->pubrelSequence.contains(id)) {
                sendPubrel(id);
            } else if (auto it = session->outgoingPublishMap.find(id);
                       it != session->outgoingPublishMap.end() && it->second.publish.getQoS() == 2) {
                session->pubrelSequence.emplace(id, session->nextSequence++);
                session->outgoingPublishMap.erase(it);
                sendPubrel(id);
                onPubrec(pubrec);
            }
        }
    }

    void Mqtt::_onPubrel(const iot::mqtt::packets::Pubrel& pubrel) {
        if (pubrel.getPacketIdentifier() == 0) {
            log().error() << "PUBREL missing packet ID";
            mqttContext->close();
        } else {
            const uint16_t pid = pubrel.getPacketIdentifier();

            if (auto publication = session->incomingPublishMap.extract(pid)) {
                distributePublish(publication.mapped());
            }

            sendPubcomp(pid);
        }

        onPubrel(pubrel);
    }

    void Mqtt::_onPubcomp(const packets::Pubcomp& pubcomp) {
        const auto id = pubcomp.getPacketIdentifier();
        if (id == 0) {
            log().error() << "PUBCOMP missing packet ID";
            mqttContext->close();
        } else {
            if (session->pubrelSequence.erase(id)) {
                released(id);
                onPubcomp(pubcomp);
            }
        }
    }

    void Mqtt::printPacket(const ControlPacket& packet, const char* direction) const {
        if (log().enabled(logger::LogLevel::Debug)) {
            auto record = log().debug();
            record << packet.getName() << ' ' << direction;

            if (const auto* publish = dynamic_cast<const packets::Publish*>(&packet)) {
                semantic::publishFields(record,
                                        clientId,
                                        publish->getTopic(),
                                        publish->getQoS(),
                                        publish->getRetain(),
                                        publish->getDup(),
                                        publish->getPacketIdentifier());
            } else {
                if (!clientId.empty()) {
                    record << ": client=" << nlohmann::json(clientId);
                }

                std::optional<uint16_t> id;
                if (const auto* ack = dynamic_cast<const packets::Puback*>(&packet)) {
                    id = ack->getPacketIdentifier();
                } else if (const auto* rec = dynamic_cast<const packets::Pubrec*>(&packet)) {
                    id = rec->getPacketIdentifier();
                } else if (const auto* rel = dynamic_cast<const packets::Pubrel*>(&packet)) {
                    id = rel->getPacketIdentifier();
                } else if (const auto* comp = dynamic_cast<const packets::Pubcomp*>(&packet)) {
                    id = comp->getPacketIdentifier();
                }

                if (id) {
                    record << "\nPacket ID: 0x" << std::hex << std::setfill('0') << std::setw(4) << *id;
                }
            }
        }
    }

    void Mqtt::printVP(const iot::mqtt::ControlPacket& packet) const {
        printPacket(packet, "received");

        if (log().enabled(logger::LogLevel::Trace)) {
            const auto bytes = packet.serializeVP();
            if (!bytes.empty()) {
                log().hexDump(logger::LogLevel::Trace, "Received data (variable header and payload)", std::as_bytes(std::span(bytes)));
            }
        }
    }

    void Mqtt::printFixedHeader(const FixedHeader& fixedHeader) const {
        if (log().enabled(logger::LogLevel::Trace)) {
            const auto bytes = fixedHeader.serialize();
            log().hexDump(logger::LogLevel::Trace, "Received data (fixed header)", std::as_bytes(std::span(bytes)));
        }

        log().debug() << "Fixed Header: PacketType: 0x" << std::hex << std::setfill('0') << std::setw(2)
                      << static_cast<uint16_t>(fixedHeader.getType()) << " (" << iot::mqtt::mqttPackageName[fixedHeader.getType()] << ")"
                      << "\nPacketFlags: 0x" << std::setw(2) << static_cast<uint16_t>(fixedHeader.getFlags())
                      << "\nRemainingLength: " << std::dec << fixedHeader.getRemainingLength();
    }

    std::string Mqtt::toHexString(const std::vector<char>& data) {
        return utils::hexDump(data);
    }

    std::string Mqtt::toHexString(const std::string& data) {
        return utils::hexDump(data);
    }

    uint8_t& Mqtt::blockCount(uint16_t id) const {
        return occupied[(id - 1U) / UINT8_MAX];
    }

    void Mqtt::released(uint16_t id) const {
        if (blockCount(nextIdentifier) == UINT8_MAX) {
            nextIdentifier = id;
        }
        --blockCount(id);
    }

    std::size_t Mqtt::pendingTransactions() const {
        return sessionActive && session ? subscriptions.size() + session->outgoingPublishMap.size() + session->pubrelSequence.size() : 0;
    }

    bool Mqtt::full() const {
        return pendingTransactions() >= UINT16_MAX;
    }

    Mqtt::Submission Mqtt::prepare(bool valid, bool acknowledged) const {
        using Status = Submission::Status;
        Submission result{Status::Submitted};
        if (!sessionActive || !session) {
            result.status = Status::NotReady;
        } else if (!valid) {
            result.status = Status::Invalid;
        } else if (acknowledged) {
            if (full()) {
                result.status = Status::Exhausted;
            } else {
                // At least one slot is free. Only sender transactions occupy this namespace.
                do {
                    while (blockCount(nextIdentifier) == UINT8_MAX) {
                        const auto nextBlock = ((nextIdentifier - 1U) / UINT8_MAX + 1) % occupied.size();
                        nextIdentifier = static_cast<uint16_t>(nextBlock * UINT8_MAX + 1);
                    }
                    result = {Status::Pending, nextIdentifier};
                    nextIdentifier = nextIdentifier == UINT16_MAX ? 1 : nextIdentifier + 1;
                } while (subscriptions.contains(result.packetIdentifier) || session->outgoingPublishMap.contains(result.packetIdentifier) ||
                         session->pubrelSequence.contains(result.packetIdentifier));
            }
        }
        return result;
    }

} // namespace iot::mqtt
