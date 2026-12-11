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

// The public JSON header provides its iterator implementation.
// IWYU pragma: no_include <nlohmann/detail/iterators/iter_impl.hpp>

#include "iot/mqtt/server/broker/Broker.h"

#include "iot/mqtt/SemanticLog.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <nlohmann/json.hpp>

// IWYU pragma: no_include <nlohmann/json_fwd.hpp>
// IWYU pragma: no_include <nlohmann/detail/iterators/iteration_proxy.hpp>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt::server::broker {

    Broker::Broker(uint8_t maxQoS, const std::string& sessionStoreFileName)
        : sessionStoreFileName(sessionStoreFileName)
        , maxQoS(maxQoS)
        , subscriptionTree(this)
        , retainTree(this) {
        if (!sessionStoreFileName.empty()) {
            std::ifstream sessionStoreFile(sessionStoreFileName);

            if (sessionStoreFile.is_open()) {
                try {
                    nlohmann::json sessionStoreJson;

                    sessionStoreFile >> sessionStoreJson;

                    for (const auto& [clientId, sessionJson] : sessionStoreJson["session_store"].items()) {
                        sessionStore[clientId].fromJson(sessionJson);
                    }
                    retainTree.fromJson(sessionStoreJson["retain_tree"]);
                    subscriptionTree.fromJson(sessionStoreJson["subscription_tree"]);

                    log().info() << "Persistent session data loaded successful";
                } catch (const nlohmann::json::exception&) {
                    log().info() << "Starting with empty session: Session store '" << sessionStoreFileName << "' empty or corrupted";

                    sessionStore.clear();
                    retainTree.clear();
                    subscriptionTree.clear();
                }

                sessionStoreFile.close();
                std::remove(sessionStoreFileName.data()); // NOLINT

                log().info() << "Restoring saved session done";
            } else {
                const int errnum = errno;
                log().sysError(logger::LogLevel::Warn, errnum, "Could not read session store '{}'", sessionStoreFileName);
            }
        } else {
            log().info() << "Session not reloaded: Session store filename empty";
        }
    }

    const logger::BoundaryLogger& Broker::log() const {
        const unsigned long generation = logger::LogManager::generation();
        if (!log_ || logGeneration_ != generation) {
            logGeneration_ = generation;
            log_.emplace(iot::mqtt::semantic::mqttBrokerLog());
        }
        return *log_;
    }

    Broker::~Broker() {
        if (!sessionStoreFileName.empty()) {
            nlohmann::json sessionStoreJson;

            for (auto& [clientId, session] : sessionStore) {
                sessionStoreJson["session_store"][clientId] = session.toJson();
            }
            sessionStoreJson["retain_tree"] = retainTree.toJson();
            sessionStoreJson["subscription_tree"] = subscriptionTree.toJson();

            if (sessionStoreJson["session_store"].empty()) {
                sessionStoreJson.erase("session_store");
            }
            if (sessionStoreJson["retain_tree"].empty()) {
                sessionStoreJson.erase("retain_tree");
            }
            if (sessionStoreJson["subscription_tree"].empty()) {
                sessionStoreJson.erase("subscription_tree");
            }

            std::ofstream sessionStoreFile(sessionStoreFileName);

            if (sessionStoreFile.is_open()) {
                if (!sessionStoreJson.empty()) {
                    sessionStoreFile << sessionStoreJson;
                }

                sessionStoreFile.close();

                log().info() << "Session store written '" << sessionStoreFileName << "'";
            } else {
                const int errnum = errno;
                log().sysError(logger::LogLevel::Error, errnum, "Could not write session store '{}'", sessionStoreFileName);
            }
        } else {
            log().info() << "Session not saved: Session store filename empty";
        }
    }

    std::shared_ptr<Broker> Broker::instance(uint8_t maxQoS, const std::string& sessionStoreFileName) {
        static const std::shared_ptr<Broker> broker = std::make_shared<Broker>(maxQoS, sessionStoreFileName);

        return broker;
    }

    void
    Broker::publish(const std::string& originClientId, const std::string& topic, const std::string& message, uint8_t qoS, bool retain) {
        subscriptionTree.publish(Message(originClientId, topic, message, qoS, retain));

        if (retain) {
            retainTree.retain(Message("", topic, message, qoS, retain));
        }
    }

    Session* Broker::newSession(const std::string& clientId, iot::mqtt::server::Mqtt* mqtt) {
        sessionStore[clientId] = iot::mqtt::server::broker::Session(mqtt);

        return &sessionStore[clientId];
    }

    Session* Broker::renewSession(const std::string& clientId, iot::mqtt::server::Mqtt* mqtt) {
        return sessionStore[clientId].renew(mqtt);
    }

    void Broker::restartSession(const std::string& clientId) {
        log().info() << "Retained: Send PUBLISH: " << clientId;
        subscriptionTree.appear(clientId);

        log().info() << "Queued: Send PUBLISH: " << clientId;
        sessionStore[clientId].publishQueued();
    }

    void Broker::retainSession(const std::string& clientId) {
        sessionStore[clientId].retain();
    }

    void Broker::deleteSession(const std::string& clientId) {
        subscriptionTree.unsubscribe(clientId);
        sessionStore.erase(clientId);
    }

    bool Broker::hasSession(const std::string& clientId) {
        return sessionStore.contains(clientId);
    }

    Mqtt* Broker::getSessionOwner(const std::string& clientId) const {
        const auto session = sessionStore.find(clientId);
        return session != sessionStore.end() ? session->second.getOwner() : nullptr;
    }

    bool Broker::hasActiveSession(const std::string& clientId) {
        return getSessionOwner(clientId) != nullptr;
    }

    bool Broker::hasRetainedSession(const std::string& clientId) {
        return hasSession(clientId) && !sessionStore[clientId].isActive();
    }

    bool Broker::isActiveSession(const std::string& clientId, const iot::mqtt::server::Mqtt* mqtt) {
        return hasSession(clientId) && sessionStore[clientId].isOwnedBy(mqtt);
    }

    void Broker::appear(const std::string& clientId, const std::string& topic, uint8_t qoS) {
        retainTree.appear(clientId, topic, qoS);
    }

    uint8_t Broker::subscribe(const std::string& clientId, const std::string& topic, uint8_t qoS) {
        qoS = std::min(maxQoS, qoS);
        uint8_t returnCode = 0;

        if (subscriptionTree.subscribe(topic, clientId, qoS)) {
            retainTree.appear(clientId, topic, qoS);

            returnCode = SUBSCRIPTION_SUCCESS | qoS;
        } else {
            returnCode = SUBSCRIPTION_FAILURE;
        }

        return returnCode;
    }

    void Broker::unsubscribe(const std::string& clientId) {
        subscriptionTree.unsubscribe(clientId);
    }

    void Broker::unsubscribe(const std::string& clientId, const std::string& topic) {
        subscriptionTree.unsubscribe(topic, clientId);
    }

    std::list<std::string> Broker::getSubscriptions(const std::string& clientId) const {
        return subscriptionTree.getSubscriptions(clientId);
    }

    std::map<std::string, std::list<std::pair<std::string, uint8_t>>> Broker::getSubscriptionTree() const {
        return subscriptionTree.getSubscriptionTree();
    }

    std::list<std::pair<std::string, std::pair<std::string, uint8_t>>> Broker::getRetainTree() const {
        return retainTree.getRetainTree();
    }

    void Broker::sendPublish(const std::string& clientId, Message& message, uint8_t qoS, bool retain) {
        log().info() << "Send PUBLISH: " << clientId;

        sessionStore[clientId].sendPublish(message, qoS, retain);
    }

} // namespace iot::mqtt::server::broker
