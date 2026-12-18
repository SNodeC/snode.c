#include "core/EventReceiver.h"
#include "core/socket/stream/SocketContext.h"
#include "net/in/stream/legacy/SocketServer.h"
#include "support/TestResult.h"
#include "tests/support/NetworkTest.h"

int main(int argc, char**) {
    using namespace tests::support;
    TestResult result;
    Runtime runtime;
    Session first, second, superseded;
    const bool deferred = argc == 2;
    int completions = 0;
    Peer peer;
    net::in::stream::legacy::SocketServer<Factory, Session&> server("context-server", first);
    server.getConfig()->Instance::forceUnrequired();
    first.onData = [&](auto* context) {
        result.expectTrue(context->sendToPeer("old"), "original context queues output");
        auto* connection = context->getSocketConnection();
        if (deferred) {
            core::EventReceiver::atNextTick([&, connection] {
                connection->setSocketContext(new Context(connection, superseded), [&] {
                    result.expectTrue(false, "superseded selection cannot complete");
                });
                auto* next = new Context(connection, second);
                connection->setSocketContext(next);
                connection->setSocketContext(next, [&] {
                    result.expectEqual(1, second.connected, "completion observes the attached replacement");
                    ++completions;
                });
            });
        } else {
            connection->setSocketContext(new Context(connection, second));
        }
    };
    std::size_t sentAtAttach = 0;
    second.onConnect = [&](auto* context) {
        sentAtAttach = context->getSocketConnection()->getTotalSent();
        result.expectTrue(context->getTotalSent() == 0, "sent counter starts at attachment");
        result.expectTrue(context->getTotalQueued() == 0 && context->getTotalProcessed() == 0, "replacement starts with no work");
        result.expectTrue(context->sendToPeer("new"), "replacement queues output");
    };
    std::string replies;
    server.listen(net::in::SocketAddress("127.0.0.1", 0), [&](const auto& address, auto status) {
        require(status == core::socket::State::OK, "listen");
        peer.connect(address.getPort());
        require(peer.write("switch") == 6, "request context replacement");
    });
    bool sent = false;
    result.expectTrue(runUntil(
                          [&] {
                              return second.disconnected == 1;
                          },
                          [&] {
                              if (second.connected && !sent && (!deferred || completions == 1)) {
                                  sent = peer.write("replacement") == 11;
                              }
                              if (second.context != nullptr && peer.fd >= 0) {
                                  char buffer[16];
                                  const int size = peer.read(buffer, sizeof(buffer));
                                  if (size > 0) {
                                      replies.append(buffer, static_cast<std::size_t>(size));
                                  }
                                  if (second.received == "replacement" && replies.size() >= 6) {
                                      result.expectTrue(replies == "oldnew", "both contexts deliver output in order");
                                      result.expectTrue(second.context->getTotalSent() == 6 - sentAtAttach &&
                                                            second.context->getTotalQueued() == 3,
                                                        "sent and queued are relative to attachment");
                                      result.expectTrue(second.context->getTotalRead() == 17 && second.context->getTotalProcessed() == 11,
                                                        "read spans both contexts, processed starts at attachment");
                                      peer.close();
                                  }
                              }
                          }),
                      "context replacement and close complete through real connection");
    result.expectEqual(deferred ? 1 : 0, completions, "only the selected protocol completes");
    result.expectEqual(0, superseded.connected, "the discarded protocol never attaches");
    result.expectEqual(1, first.connected, "initial context attached once");
    result.expectEqual(1, first.disconnected, "initial context detached once");
    result.expectEqual(1, second.connected, "replacement context attached once");
    result.expectEqual(1, second.disconnected, "replacement context detached once");
    result.expectTrue(first.received == "switch" && second.received == "replacement", "data reaches the current context only");
    return result.processResult();
}
