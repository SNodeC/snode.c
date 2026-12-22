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

#include "iot/mqtt/server/broker/SubscriptionTree.h"

#include "iot/mqtt/SemanticLog.h"
#include "iot/mqtt/Topic.h"
#include "iot/mqtt/server/broker/Broker.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt::server::broker {

    SubscriptionTree::SubscriptionTree(iot::mqtt::server::broker::Broker* broker)
        : broker(broker) {
    }

    const logger::BoundaryLogger& SubscriptionTree::log() const {
        const unsigned long generation = logger::LogManager::generation();
        if (!log_ || logGeneration_ != generation) {
            logGeneration_ = generation;
            log_.emplace(iot::mqtt::semantic::mqttBrokerLog());
        }
        return *log_;
    }

    bool SubscriptionTree::subscribe(const std::string& topic, const std::string& clientId, uint8_t qoS) {
        bool success = false;

        if (isValidTopicFilter(topic)) {
            head.subscribe(clientId, qoS, topic);

            success = true;
        } else {
            log().error() << "Subscribe: Invalid topic: " << topic;
        }

        return success;
    }

    void SubscriptionTree::publish(Message&& message) {
        if (isValidTopicName(message.getTopic())) {
            std::map<std::string, uint8_t> recipients;
            head.collectRecipients(message, message.getTopic(), recipients, true);

            for (const auto& [clientId, qoS] : recipients) {
                broker->sendPublish(clientId, message, qoS, false);
            }
        } else {
            log().error() << "Publish: Invalid topic: " << message.getTopic();
        }
    }

    void SubscriptionTree::unsubscribe(const std::string& topic, const std::string& clientId) {
        if (isValidTopicFilter(topic)) {
            head.unsubscribe(clientId, topic);
        } else {
            log().error() << "Unsubscribe: Invalid topic: " << topic;
        }
    }

    void SubscriptionTree::unsubscribe(const std::string& clientId) {
        head.unsubscribe(clientId);
    }

    std::list<std::string> SubscriptionTree::getSubscriptions(const std::string& clientId) const {
        return head.getSubscriptions(clientId);
    }

    std::map<std::string, std::list<std::pair<std::string, uint8_t>>> SubscriptionTree::getSubscriptionTree() const {
        return head.getSubscriptionTree();
    }

    void SubscriptionTree::fromJson(const nlohmann::json& json) {
        if (!json.empty()) {
            head.fromJson(json);
        }
    }

    nlohmann::json SubscriptionTree::toJson() const {
        return head.toJson();
    }

    void SubscriptionTree::clear() {
        head = TopicLevel("");
    }

    SubscriptionTree::TopicLevel::TopicLevel(const std::string& topicLevel)
        : topicLevel(topicLevel) {
    }

    const logger::BoundaryLogger& SubscriptionTree::TopicLevel::log() const {
        const unsigned long generation = logger::LogManager::generation();
        if (!log_ || logGeneration_ != generation) {
            logGeneration_ = generation;
            log_.emplace(iot::mqtt::semantic::mqttBrokerLog());
        }
        return *log_;
    }

    void SubscriptionTree::TopicLevel::subscribe(const std::string& clientId, uint8_t qoS, std::optional<std::string_view> topic) {
        if (topic) {
            const std::string level(takeTopicLevel(topic));
            topicLevels.try_emplace(level, level).first->second.subscribe(clientId, qoS, topic);
        } else {
            log().info() << "Subscribe";
            log().info() << "ClientId: " << clientId;
            clientIds[clientId] = qoS;
        }
    }

    void SubscriptionTree::TopicLevel::collectRecipients(const Message& message,
                                                         std::optional<std::string_view> topic,
                                                         std::map<std::string, uint8_t>& recipients,
                                                         bool root) const {
        const bool matchWildcard = !root || !message.getTopic().starts_with('$');
        if (topic) {
            const std::string level(takeTopicLevel(topic));
            if (const auto exact = topicLevels.find(level); exact != topicLevels.end()) {
                exact->second.collectRecipients(message, topic, recipients);
            }
            if (const auto plus = topicLevels.find("+"); matchWildcard && plus != topicLevels.end()) {
                plus->second.collectRecipients(message, topic, recipients);
            }
        } else {
            const auto& log = this->log();
            log.info() << "Found match:";
            log.info() << "Topic: '" << message.getTopic() << "'";
            log.hexDump(logger::LogLevel::Info, "Message", message.getMessage());
            for (const auto& [clientId, qoS] : clientIds) {
                auto& highestQoS = recipients[clientId];
                highestQoS = std::max(highestQoS, qoS);
            }
        }
        if (const auto hash = topicLevels.find("#"); matchWildcard && hash != topicLevels.end()) {
            hash->second.collectRecipients(message, std::nullopt, recipients);
        }
    }

    bool SubscriptionTree::TopicLevel::unsubscribe(const std::string& clientId, std::optional<std::string_view> topic) {
        if (!topic) {
            if (clientIds.erase(clientId) != 0) {
                log().info() << "Unsubscribe";
                log().info() << "ClientId: " << clientId;
                log().info() << "Topic: " << topicLevel;
            }
        } else {
            const std::string topicLevel(takeTopicLevel(topic));

            auto&& it = topicLevels.find(topicLevel);
            if (it != topicLevels.end()) {
                if (it->second.unsubscribe(clientId, topic)) {
                    log().debug() << "Erase Topic: " << it->first;

                    topicLevels.erase(it);
                }
            }
        }

        return clientIds.empty() && topicLevels.empty();
    }

    bool SubscriptionTree::TopicLevel::unsubscribe(const std::string& clientId) {
        if (clientIds.erase(clientId) != 0) {
            log().info() << "Unsubscribe";
            log().info() << "ClientId: " << clientId;
            log().info() << "Topic: " << topicLevel;
        }

        for (auto it = topicLevels.begin(); it != topicLevels.end();) {
            if (it->second.unsubscribe(clientId)) {
                log().debug() << "Erase Topic: " << it->first;

                it = topicLevels.erase(it);
            } else {
                ++it;
            }
        }

        return clientIds.empty() && topicLevels.empty();
    }

    nlohmann::json SubscriptionTree::TopicLevel::toJson() const {
        nlohmann::json json;

        for (const auto& [topicLevelName, topicLevel] : topicLevels) {
            json["topic_filter"][topicLevelName] = topicLevel.toJson();
        }

        for (const auto& [subscriber, qoS] : clientIds) {
            json["qos_map"][subscriber] = qoS;
        }

        return json;
    }

    std::list<std::string> SubscriptionTree::TopicLevel::getSubscriptions(const std::string& clientId) const {
        return getSubscriptions("", clientId);
    }

    std::map<std::string, std::list<std::pair<std::string, uint8_t>>> SubscriptionTree::TopicLevel::getSubscriptionTree() const {
        return getSubscriptionTree("");
    }

    std::list<std::string> SubscriptionTree::TopicLevel::getSubscriptions(const std::string& absoluteTopicLevel,
                                                                          const std::string& clientId) const {
        std::list<std::string> topicLevelList;

        for (const auto& [topicLevelName, nextTopicLevel] : topicLevels) {
            const std::string currentAbsoluteTopicLevel = absoluteTopicLevel + topicLevelName;

            if (nextTopicLevel.clientIds.contains(clientId)) {
                topicLevelList.push_back(currentAbsoluteTopicLevel);
            }

            topicLevelList.splice(topicLevelList.end(), nextTopicLevel.getSubscriptions(currentAbsoluteTopicLevel + "/", clientId));
        }

        return topicLevelList;
    }

    std::map<std::string, std::list<std::pair<std::string, uint8_t>>>
    SubscriptionTree::TopicLevel::getSubscriptionTree(const std::string& absoluteTopicLevel) const {
        std::map<std::string, std::list<std::pair<std::string, uint8_t>>> topicLevelTree;

        for (const auto& [topicLevelName, nextTopicLevel] : topicLevels) {
            const std::string composedAbsoluteTopicLevelName = absoluteTopicLevel + topicLevelName;

            for (const auto& clientId : nextTopicLevel.clientIds) {
                topicLevelTree[composedAbsoluteTopicLevelName].emplace_back(clientId);
            }

            std::map<std::string, std::list<std::pair<std::string, uint8_t>>> subSubscriptionTree =
                nextTopicLevel.getSubscriptionTree(composedAbsoluteTopicLevelName + "/");

            topicLevelTree.insert(subSubscriptionTree.begin(), subSubscriptionTree.end());
        }

        return topicLevelTree;
    }

    SubscriptionTree::TopicLevel& SubscriptionTree::TopicLevel::fromJson(const nlohmann::json& json) {
        clientIds.clear();
        topicLevels.clear();

        if (json.contains("qos_map")) {
            for (const auto& subscriber : json["qos_map"].items()) {
                clientIds.emplace(subscriber.key(), subscriber.value());
            }
        }

        if (json.contains("topic_filter")) {
            for (const auto& topicLevelItem : json["topic_filter"].items()) {
                topicLevels.emplace(topicLevelItem.key(), TopicLevel(topicLevelItem.key()).fromJson(topicLevelItem.value()));
            }
        }

        return *this;
    }

} // namespace iot::mqtt::server::broker
