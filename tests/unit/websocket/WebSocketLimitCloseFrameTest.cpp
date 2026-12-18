#include "core/socket/stream/SocketContextFactory.h"
#include "iot/mqtt/server/Mqtt.h"
#include "iot/mqtt/server/SubProtocol.h"
#include "iot/mqtt/server/broker/Broker.h"
#include "net/config/ConfigInstance.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "support/TestResult.h"
#include "tests/support/NetworkTest.h"
#include "tests/unit/mqtt/MqttTestConnection.h"
#include "web/http/ConfigWebSocket.h"
#include "web/http/SocketContextUpgradeFactory.hpp"
#include "web/websocket/SocketContextUpgrade.h"
#include "web/websocket/SocketContextUpgrade.hpp"
#include "web/websocket/server/SubProtocol.h"

#include <cstddef>
#include <stdint.h>
#include <string_view>
#include <vector>

namespace {
    struct DummyRequest {};

    struct DummyResponse {};

    struct DummySubProtocol {
        void attach() {
        }

        void detach() {
        }

        void onMessageStart(int) {
            ++messageStarts;
        }

        void onMessageData(const char*, std::size_t) {
        }

        void onMessageEnd() {
        }

        void onMessageError(uint16_t status) {
            ++messageErrors;
            lastError = status;
        }

        void onPongReceived() {
        }

        bool onSignal(int) {
            return true;
        }

        std::string name{"limit-close-frame-test"};
        int messageStarts = 0;
        int messageErrors = 0;
        uint16_t lastError = 0;
    };

    class TestUpgradeFactory : public web::http::SocketContextUpgradeFactory<DummyRequest, DummyResponse> {
    public:
        std::string name() override {
            return "limit-close-frame-test";
        }

    private:
        web::http::SocketContextUpgrade<DummyRequest, DummyResponse>*
        create(core::socket::stream::SocketConnection*, DummyRequest*, DummyResponse*) override {
            return nullptr;
        }

        void checkRefCount() override {
        }
    };

    class Context : public web::websocket::SocketContextUpgrade<DummySubProtocol, DummyRequest, DummyResponse> {
        using Super = web::websocket::SocketContextUpgrade<DummySubProtocol, DummyRequest, DummyResponse>;

    public:
        Context(core::socket::stream::SocketConnection* connection, TestUpgradeFactory& factory, DummySubProtocol& protocol)
            : Super(connection, &factory, Role::SERVER) {
            subProtocol = &protocol;
        }
    };

    class MqttContext : public web::websocket::SocketContextUpgrade<web::websocket::server::SubProtocol, DummyRequest, DummyResponse> {
        using Super = web::websocket::SocketContextUpgrade<web::websocket::server::SubProtocol, DummyRequest, DummyResponse>;

    public:
        MqttContext(core::socket::stream::SocketConnection* connection, TestUpgradeFactory& factory)
            : Super(connection, &factory, Role::SERVER)
            , mqtt(this, "mqtt", new iot::mqtt::server::Mqtt("packet-limit", std::make_shared<iot::mqtt::server::broker::Broker>(2, ""))) {
            subProtocol = &mqtt;
        }

    private:
        iot::mqtt::server::SubProtocol mqtt;
    };

    class Factory : public core::socket::stream::SocketContextFactory {
    public:
        Factory(TestUpgradeFactory& factory, DummySubProtocol* protocol)
            : factory(factory)
            , protocol(protocol) {
        }

        core::socket::stream::SocketContext* create(core::socket::stream::SocketConnection* connection) override {
            core::socket::stream::SocketContext* context = nullptr;
            if (protocol) {
                context = new Context(connection, factory, *protocol);
            } else {
                context = new MqttContext(connection, factory);
            }
            return context;
        }

    private:
        TestUpgradeFactory& factory;
        DummySubProtocol* protocol;
    };
} // namespace

int main(int argc, char** argv) {
    const bool mqtt = argc == 2;
    const bool malformed = mqtt && std::string_view(argv[1]) == "malformed";
    using tests::support::require;
    tests::support::TestResult result;
    tests::support::Runtime runtime;
    tests::support::Peer peer;
    TestUpgradeFactory upgrade;
    DummySubProtocol protocol;
    net::in::stream::legacy::SocketServer<Factory, TestUpgradeFactory&, DummySubProtocol*> server(
        "frame-limit", upgrade, mqtt ? nullptr : &protocol);
    server.getConfig()->Instance::forceUnrequired();
    constexpr int pings = 64;
    if (!mqtt) {
        server.getConfig()->net::config::ConfigInstance::template newSubCommand<web::http::ConfigWebSocket>()->setMaximumFrameBytes(2);
    }
    server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& addr, auto status) {
        require(status == core::socket::State::OK, "listen");
        peer.connect(addr.getPort());
        if (mqtt) {
            // One packet can cross messages and multiple packets can share one message.
            const auto connect = tests::mqtt::connectPacket("ws", true);
            std::string messages("\x82\x81\0\0\0\0", 6);
            messages.push_back(connect.front());
            messages.push_back(char(0x02));
            messages.push_back(static_cast<char>(0x80 + connect.size() - 1 + 2));
            messages.append(4, '\0');
            messages.append(connect.data() + 1, connect.size() - 1);
            messages.append("\xc0\0", 2);
            require(peer.write(messages) == static_cast<int>(messages.size()), "send CONNECT and PINGREQ");
        } else {
            const char frame[] = {char(0x81), char(0x83), 1, 2, 3, 4, 'a', 'b', 'c'};
            require(peer.write(std::string(frame, sizeof(frame))) == sizeof(frame), "send oversized masked frame");
        }
    });
    std::string wire;
    bool receivedBeforeFin = false;
    result.expectTrue(tests::support::runUntil(
                          [&] {
                              return wire.size() >= (mqtt ? 10U + 4U * pings : 4U);
                          },
                          [&] {
                              if (peer.fd >= 0) {
                                  char data[128];
                                  const int n = peer.read(data, sizeof(data));
                                  if (n > 0) {
                                      wire.append(data, static_cast<std::size_t>(n));
                                      if (mqtt && !receivedBeforeFin && wire.size() >= 10) {
                                          receivedBeforeFin = true;
                                          std::string more("\x80\x80\0\0\0\0", 6);
                                          for (int i = 1; i < pings; ++i) {
                                              more.append("\x82\x82\0\0\0\0\xc0\0", 8);
                                          }
                                          if (malformed) {
                                              // Reserved MQTT packet type within a valid binary frame.
                                              more.append("\x82\x82\0\0\0\0\0\0", 8);
                                          } else {
                                              // Split an 8 MiB + 1 Remaining Length across two non-final fragments.
                                              more.append("\x02\x82\0\0\0\0\x30\x81\0\x83\0\0\0\0\x80\x80\x04", 17);
                                          }
                                          require(peer.write(more) == static_cast<int>(more.size()), "send messages and split header");
                                      }
                                  }
                              }
                          }),
                      "size violation emits close frame on real socket");
    if (mqtt) {
        result.expectTrue(receivedBeforeFin, "CONNECT and PINGREQ processed before FIN");
        std::string replies("\x82\x04\x20\x02\0\0", 6);
        for (int i = 0; i < pings; ++i) {
            replies.append("\x82\x02\xd0\0", 4);
        }
        result.expectTrue(wire.starts_with(replies), "CONNACK and PINGRESP arrive in order");
        const char closeHeader[] = {char(0x88), char(malformed ? 16 : 2), 3, char(malformed ? 0xea : 0xf1)};
        result.expectTrue(wire.starts_with(replies + std::string(closeHeader, sizeof(closeHeader))),
                          malformed ? "malformed MQTT closes with 1002" : "oversized MQTT closes with 1009 before FIN");
    } else {
        const char expected[] = {char(0x88), 2, 3, char(0xf1)};
        result.expectTrue(wire == std::string(expected, sizeof(expected)), "wire close code is 1009");
        result.expectEqual(1, protocol.messageErrors, "one protocol error");
        result.expectEqual(1009, protocol.lastError, "application receives message-too-big status");
        result.expectEqual(0, protocol.messageStarts, "oversized message never reaches application");
    }
    return result.processResult();
}
