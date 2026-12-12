// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#ifndef MQTT_TEST_CONNECTION_H
#define MQTT_TEST_CONNECTION_H
#include "core/socket/SocketAddress.h"
#include "core/socket/stream/SocketConnection.h"
#include "iot/mqtt/MqttContext.h"
#include "iot/mqtt/packets/Connect.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tests::mqtt {
    class DummyAddress final : public core::socket::SocketAddress {
    public:
        std::string toString(bool = true) const override {
            return {};
        }
    };

    class FakeSocketConnection final : public core::socket::stream::SocketConnection {
    public:
        FakeSocketConnection(std::uint64_t id, const std::string& name)
            : SocketConnection(-1, id, name, nullptr) {
        }

        ~FakeSocketConnection() override = default;

        int getFd() const override {
            return -1;
        }

        bool sendToPeer(const char*, std::size_t) override {
            return true;
        }

        bool streamToPeer(core::pipe::Source*) override {
            return false;
        }

        void streamEof() override {
        }

        std::size_t readFromPeer(char*, std::size_t) override {
            return 0;
        }

        void shutdownRead() override {
        }

        void shutdownWrite() override {
        }

        const core::socket::SocketAddress& getBindAddress() const override {
            return address;
        }

        const core::socket::SocketAddress& getLocalAddress() const override {
            return address;
        }

        const core::socket::SocketAddress& getRemoteAddress() const override {
            return address;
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
        DummyAddress address;
    };

    class BufferContext final : public iot::mqtt::MqttContext {
    public:
        BufferContext(iot::mqtt::Mqtt* mqtt, FakeSocketConnection& socketConnection, std::vector<char> input)
            : MqttContext(mqtt)
            , socketConnection(socketConnection)
            , input(std::move(input)) {
        }

        std::size_t recv(char* chunk, std::size_t length) override {
            const std::size_t count = std::min(length, input.size() - offset);
            std::copy_n(input.data() + static_cast<std::ptrdiff_t>(offset), count, chunk);
            offset += count;
            return count;
        }

        bool send(const char* chunk, std::size_t length) override {
            if (accept) {
                output.insert(output.end(), chunk, chunk + static_cast<std::ptrdiff_t>(length));
            }
            return accept;
        }

        core::socket::stream::SocketConnection* getSocketConnection() const override {
            return &socketConnection;
        }

        void end() override {
            ended = true;
        }

        void close() override {
            closed = true;
        }

        void receive(const std::vector<char>& packet) {
            input.insert(input.end(), packet.begin(), packet.end());
            process();
        }

        void process() {
            while (!closed && offset < input.size() && onReceivedFromPeer() != 0) {
            }
        }

        bool accept = true;
        bool ended = false;
        bool closed = false;
        std::vector<char> output;

    private:
        FakeSocketConnection& socketConnection;
        std::vector<char> input;
        std::size_t offset = 0;
    };

    inline std::vector<char> connectPacket(const std::string& clientId, bool cleanSession) {
        return iot::mqtt::packets::Connect(clientId, 0, cleanSession, "", "", 0, false, "", "", false).serialize();
    }

} // namespace tests::mqtt
#endif
