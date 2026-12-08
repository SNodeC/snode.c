// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#pragma once

#include "core/socket/SocketAddress.h"
#include "core/socket/stream/SocketConnection.h"

#include <cstring>
#include <string>
#include <string_view>

namespace tests::http {
    class TestSocketAddress : public core::socket::SocketAddress {
    public:
        std::string toString(bool = true) const override {
            return "http-upgrade-address";
        }
    };

    class TestSocketConnection : public core::socket::stream::SocketConnection {
    public:
        TestSocketConnection()
            : SocketConnection(41, 314, "http-upgrade-server", nullptr) {
        }

        int getFd() const override {
            return 41;
        }

        bool sendToPeer(const char* data, std::size_t size) override {
            written.append(data, size);
            return true;
        }

        bool streamToPeer(core::pipe::Source*) override {
            return false;
        }

        void streamEof() override {
        }

        std::string written;
        std::string_view input = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";

        std::size_t readFromPeer(char* data, std::size_t size) override {
            const auto part = input.substr(0, size);
            std::memcpy(data, part.data(), part.size());
            input.remove_prefix(part.size());
            return part.size();
        }

        void shutdownRead() override {
        }

        void shutdownWrite() override {
        }

        const core::socket::SocketAddress& getBindAddress() const override {
            return testAddress();
        }

        const core::socket::SocketAddress& getLocalAddress() const override {
            return testAddress();
        }

        const core::socket::SocketAddress& getRemoteAddress() const override {
            return testAddress();
        }

        void close() override {
        }

        void setTimeout(const utils::Timeval&) override {
        }

        void setReadTimeout(const utils::Timeval&) override {
        }

        void setWriteTimeout(const utils::Timeval&) override {
        }

        std::size_t getTotalSent() const override {
            return 0;
        }

        std::size_t getTotalQueued() const override {
            return 0;
        }

        std::size_t getTotalRead() const override {
            return 0;
        }

        std::size_t getTotalProcessed() const override {
            return 0;
        }

    private:
        static const core::socket::SocketAddress& testAddress() {
            static const TestSocketAddress address;
            return address;
        }
    };
} // namespace tests::http
