// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "utils/base64.h"

#include "tests/support/TestResult.h"

#include <cstddef>
#include <cstdlib>
#include <initializer_list>
#include <string>

namespace {
    void checkVector(tests::support::TestResult& result, const std::string& bytes, const std::string& encoded) {
        result.expectTrue(base64::base64_encode(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()) == encoded,
                          "encode to " + encoded);
        result.expectTrue(base64::base64_decode(encoded) == bytes, "decode " + encoded);
    }

    struct CheckAtExit {
        ~CheckAtExit() {
            tests::support::TestResult result;
            checkVector(result, std::string("\0\xff\xfe\0", 4), "AP/+AA==");
            if (result.processResult() != EXIT_SUCCESS) {
                std::abort();
            }
        }
    };
} // namespace

int main() {
    // Register the destructor before either function first initializes any local statics.
    static const CheckAtExit checkAtExit;
    tests::support::TestResult result;

    // RFC 4648, section 10
    checkVector(result, "", "");
    checkVector(result, "f", "Zg==");
    checkVector(result, "fo", "Zm8=");
    checkVector(result, "foo", "Zm9v");
    checkVector(result, "foob", "Zm9vYg==");
    checkVector(result, "fooba", "Zm9vYmE=");
    checkVector(result, "foobar", "Zm9vYmFy");

    for (const std::size_t size : {256U, 65535U, 65536U, 65537U}) {
        std::string bytes(size, '\0');
        for (std::size_t i = 0; i < size; ++i) {
            bytes[i] = static_cast<char>(i % 256);
        }
        const auto encoded = base64::base64_encode(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
        result.expectTrue(base64::base64_decode(encoded) == bytes, "binary round trip at " + std::to_string(size) + " bytes");
    }

    result.expectTrue(base64::base64_decode("Zg=ignored") == "f", "padding terminates decoding");
    result.expectTrue(base64::base64_decode("Zm8!ignored") == "fo", "invalid character terminates decoding");
    result.expectTrue(base64::serverWebSocketKey("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", "RFC 6455 handshake");

    return result.processResult();
}
