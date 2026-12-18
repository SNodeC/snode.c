// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#ifndef UTILS_UTF8_H
#define UTILS_UTF8_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace utils {

    class Utf8 {
    public:
        /// A non-final chunk may end partway through a scalar value.
        bool accept(std::string_view bytes, bool final = true) {
            bool valid = true;
            for (std::size_t i = 0; valid && i < bytes.size(); ++i) {
                const auto byte = static_cast<uint8_t>(bytes[i]);
                if (remaining != 0) {
                    valid = byte >= minimum && byte <= maximum;
                    --remaining;
                    minimum = 0x80;
                    maximum = 0xbf;
                } else if (byte >= 0x80) {
                    valid = byte >= 0xc2 && byte <= 0xf4;
                    remaining = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
                    // Restrict the first continuation to exclude overlong forms, surrogates and values above U+10FFFF.
                    minimum = byte == 0xe0 ? 0xa0 : byte == 0xf0 ? 0x90 : 0x80;
                    maximum = byte == 0xed ? 0x9f : byte == 0xf4 ? 0x8f : 0xbf;
                }
            }
            return valid && (!final || remaining == 0);
        }

    private:
        uint8_t remaining = 0;
        uint8_t minimum = 0x80;
        uint8_t maximum = 0xbf;
    };

} // namespace utils

#endif // UTILS_UTF8_H
