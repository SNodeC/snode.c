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

#include "iot/mqtt/types/String.h"

#include "iot/mqtt/types/TypeBase.hpp"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cstdint>
#include <vector>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace iot::mqtt::types {

    String::String()
        : TypeBase(0) {
    }

    String::String(const std::string& value) {
        this->value = std::vector<char>(value.begin(), value.end());
        stringLength = static_cast<uint16_t>(value.size());
    }

    String::~String() {
    }

    std::size_t String::deserialize(MqttContext* mqttContext) {
        bool error = false;
        return deserialize(mqttContext, error, UINT16_MAX);
    }

    std::size_t String::deserialize(MqttContext* mqttContext, bool& error, std::size_t maximum) {
        std::size_t consumed = 0;

        switch (state) {
            case 0:
                consumed = stringLength.deserialize(mqttContext);
                if (!stringLength.isComplete()) {
                    break;
                }

                if (stringLength > maximum) {
                    error = true;
                    break;
                }
                setSize(stringLength);
                state++;
                [[fallthrough]];
            case 1:
                consumed += TypeBase::deserialize(mqttContext);
                break;
        }

        return consumed;
    }

    std::size_t String::deserializeUtf8(MqttContext* mqttContext, bool& error) {
        const auto consumed = deserialize(mqttContext);
        if (isComplete()) {
            error = error || !isValid({value.data(), value.size()});
        }
        return consumed;
    }

    bool String::isValid(std::string_view value) {
        return value.size() <= UINT16_MAX && value.find('\0') == std::string_view::npos && isValidUtf8(value);
    }

    bool String::isValidUtf8(std::string_view value) {
        bool error = false;
        std::size_t pos = 0;
        while (!error && pos < value.size()) {
            const auto lead = static_cast<uint8_t>(value[pos++]);
            if ((lead >= 0x80 && lead < 0xc2) || lead > 0xf4) {
                error = true;
            } else if (lead >= 0xc2) {
                const unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
                uint32_t scalar = lead & (0x7f >> (count + 1));
                error = count > value.size() - pos;
                for (unsigned n = 0; !error && n < count; ++n) {
                    const auto next = static_cast<uint8_t>(value[pos++]);
                    error = (next & 0xc0) != 0x80;
                    scalar = (scalar << 6) | (next & 0x3f);
                }
                error = error || (count == 2 && scalar < 0x800) || (count == 3 && scalar < 0x10000) ||
                        (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff;
            }
        }
        return !error;
    }

    std::vector<char> String::serialize() const {
        std::vector<char> returnVector = stringLength.serialize();
        returnVector.insert(returnVector.end(), value.begin(), value.end());

        return returnVector;
    }

    String& String::operator=(const std::string& newValue) {
        value = std::vector<char>(newValue.begin(), newValue.end());
        stringLength = static_cast<uint16_t>(value.size());

        return *this;
    }

    String::operator std::string() const {
        return std::string(value.begin(), value.end());
    }

    bool String::operator==(const std::string& rhsValue) const {
        return static_cast<std::string>(*this) == rhsValue;
    }

    bool String::operator!=(const std::string& rhsValue) const {
        return static_cast<std::string>(*this) != rhsValue;
    }

    void String::reset([[maybe_unused]] std::size_t size) {
        stringLength.reset();
        TypeBase::reset(0);

        state = 0;
    }

    template class TypeBase<std::string>;

} // namespace iot::mqtt::types
