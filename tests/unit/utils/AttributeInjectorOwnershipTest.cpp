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

#include "tests/support/TestResult.h"
#include "utils/AttributeInjector.h"

#include <string>
#include <utility>

namespace {
    struct Attribute {
        std::string payload;
        static inline int copies = 0;

        Attribute() = default;

        explicit Attribute(std::string payload)
            : payload(std::move(payload)) {
        }

        Attribute(const Attribute& other)
            : payload(other.payload) {
            ++copies;
        }

        Attribute(Attribute&&) noexcept = default;
        Attribute& operator=(const Attribute&) = default;
        Attribute& operator=(Attribute&&) noexcept = default;
    };

    struct CopyOnlyAttribute {
        std::string payload;
        static inline int copies = 0;

        CopyOnlyAttribute() = default;

        CopyOnlyAttribute(const CopyOnlyAttribute& other)
            : payload(other.payload) {
            ++copies;
        }

        CopyOnlyAttribute& operator=(const CopyOnlyAttribute&) = default;
    };
} // namespace

int main() {
    tests::support::TestResult result;
    utils::SingleAttributeInjector single;
    Attribute first(std::string(4096, 'a'));
    const char* firstData = first.payload.data();
    Attribute::copies = 0;
    result.expectTrue(single.setAttribute(std::move(first)), "single accepts owned attribute");
    result.expectEqual(0, Attribute::copies, "single transfers without copying payload");
    bool foundSingle = false;
    single.getAttribute<Attribute>([&](Attribute& stored) {
        foundSingle = true;
        result.expectTrue(stored.payload.data() == firstData, "single retains original payload storage");
        result.expectTrue(stored.payload == std::string(4096, 'a'), "single preserves payload");
    });
    result.expectTrue(foundSingle, "single finds the stored attribute");
    Attribute rejected(std::string(4096, 'b'));
    result.expectTrue(!single.setAttribute(std::move(rejected)), "single rejects duplicate");
    result.expectTrue(rejected.payload == std::string(4096, 'b'), "rejection leaves caller ownership intact");
    Attribute borrowed(std::string(4096, 'c'));
    Attribute::copies = 0;
    result.expectTrue(single.setAttribute(borrowed, true), "single overwrites from borrowed value");
    result.expectEqual(1, Attribute::copies, "single copies borrowed payload once");
    result.expectTrue(borrowed.payload == std::string(4096, 'c'), "borrowed source remains unchanged");

    utils::MultibleAttributeInjector multiple;
    Attribute owned(std::string(4096, 'd'));
    const char* ownedData = owned.payload.data();
    Attribute::copies = 0;
    result.expectTrue(multiple.setAttribute(std::move(owned), "key"), "multiple accepts owned attribute");
    result.expectEqual(0, Attribute::copies, "multiple transfers without copying payload");
    result.expectTrue(multiple.getAttribute<Attribute>(
                          [&](Attribute& stored) {
                              result.expectTrue(stored.payload.data() == ownedData, "multiple retains original storage");
                          },
                          "key"),
                      "multiple finds the stored attribute");
    result.expectTrue(!multiple.setAttribute(std::move(rejected), "key"), "multiple rejects duplicate");
    result.expectTrue(rejected.payload == std::string(4096, 'b'), "multiple rejection preserves caller value");
    Attribute::copies = 0;
    result.expectTrue(multiple.setAttribute(borrowed, "key", true), "multiple overwrites from borrowed value");
    result.expectEqual(1, Attribute::copies, "multiple copies borrowed payload once");

    CopyOnlyAttribute copyOnly;
    copyOnly.payload = std::string(4096, 'e');
    CopyOnlyAttribute::copies = 0;
    result.expectTrue(single.setAttribute(copyOnly, true), "single still accepts copy-only attributes");
    result.expectEqual(1, CopyOnlyAttribute::copies, "single does not add a second copy for a non-movable attribute");
    CopyOnlyAttribute::copies = 0;
    result.expectTrue(multiple.setAttribute(copyOnly, "copy-only"), "multiple still accepts copy-only attributes");
    result.expectEqual(1, CopyOnlyAttribute::copies, "multiple does not add a second copy for a non-movable attribute");
    return result.processResult();
}
