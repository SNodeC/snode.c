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

#ifndef IOT_MQTT_TOPIC_H
#define IOT_MQTT_TOPIC_H

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt {

    bool isValidTopicName(std::string_view name);
    bool isValidTopicFilter(std::string_view filter);
    /// Match one concrete MQTT 3.1.1 name against a filter. Invalid inputs never match.
    /// This does not establish permission to subscribe to a filter.
    bool matchTopic(std::string_view topic, std::string_view filter);

    std::string_view takeTopicLevel(std::optional<std::string_view>& remaining);

    class Topic {
    public:
        Topic(const std::string& name, uint8_t qoS);
        Topic(const Topic&) = default;

        Topic& operator=(const Topic&) = default;

        ~Topic();

        const std::string& getName() const;
        uint8_t getQoS() const;

    private:
        std::string name;
        uint8_t qoS;
    };

} // namespace iot::mqtt

#endif // IOT_MQTT_TOPIC_H
