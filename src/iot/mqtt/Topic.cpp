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

#include "iot/mqtt/Topic.h"

#include "iot/mqtt/types/String.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt {

    std::string_view takeTopicLevel(std::optional<std::string_view>& remaining) {
        const auto separator = remaining->find('/');
        const auto level = remaining->substr(0, separator);
        if (separator == std::string_view::npos) {
            remaining.reset();
        } else {
            remaining->remove_prefix(separator + 1);
        }
        return level;
    }

    bool isValidTopicName(std::string_view name) {
        return !name.empty() && types::String::isValidUtf8(name) && name.find_first_of("+#") == std::string_view::npos;
    }

    bool isValidTopicFilter(std::string_view filter) {
        bool valid = !filter.empty() && types::String::isValidUtf8(filter);
        std::optional<std::string_view> remaining(filter);
        while (valid && remaining) {
            const auto level = takeTopicLevel(remaining);
            valid = level == "+" || (level == "#" && !remaining) || level.find_first_of("+#") == std::string_view::npos;
        }
        return valid;
    }

    bool matchTopic(std::string_view topic, std::string_view filter) {
        bool matches = isValidTopicName(topic) && isValidTopicFilter(filter) &&
                       !(topic.starts_with('$') && (filter.starts_with('+') || filter.starts_with('#')));
        std::optional<std::string_view> name(topic);
        std::optional<std::string_view> pattern(filter);
        while (matches && pattern && *pattern != "#") {
            const auto level = takeTopicLevel(pattern);
            if (name) {
                const auto actual = takeTopicLevel(name);
                matches = level == "+" || level == actual;
            } else {
                matches = false;
            }
        }
        return matches && (pattern || !name);
    }

    Topic::Topic(const std::string& name, uint8_t qoS)
        : name(name)
        , qoS(qoS) {
    }

    Topic::~Topic() {
    }

    const std::string& Topic::getName() const {
        return name;
    }

    uint8_t Topic::getQoS() const {
        return qoS;
    }

} // namespace iot::mqtt
