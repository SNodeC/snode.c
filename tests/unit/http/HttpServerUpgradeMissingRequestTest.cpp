#include "HttpTestConnection.h"
#include "core/SNodeC.h"
#include "log/Logger.h"
#include "tests/support/DispatchTick.h"
#include "tests/support/SemanticLogCapture.h"
#include "tests/support/TestResult.h"
#include "web/http/server/Response.h"
#include "web/http/server/SocketContext.h"

#include <cstddef>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

using tests::http::TestSocketConnection;

int main(int argc, char** argv) {
    core::SNodeC::init(argc, argv);
    tests::support::TestResult result;
    tests::support::SemanticLogCapture capture("snodec-http-server-missing-upgrade-request");

    logger::Logger::setLogLevel(6);
    logger::LogManager::setGlobalLevel(logger::LogLevel::Debug);
    logger::LogManager::setFormat(logger::LogManager::Format::Json);
    logger::LogManager::freeze();

    TestSocketConnection connection;
    struct Context : web::http::server::SocketContext {
        using core::socket::stream::SocketContext::readFromPeer;
        using SocketContext::SocketContext;
    };
    std::shared_ptr<web::http::server::Response> response;
    Context context(&connection, [&](const auto&, const auto& current) {
        response = current;
    });
    while (!connection.input.empty() && context.readFromPeer() != 0) {
    }
    result.expectTrue(response != nullptr, "request parsed");
    int callbackCount = 0;
    std::string selectedProtocol = "not-empty";

    result.expectTrue(response->isConnected(), "missing upgrade request starts with a connected response");
    result.expectTrue(connection.getSocketContext() == nullptr, "connection starts without an installed upgrade context");

    response->upgrade(nullptr, [&callbackCount, &selectedProtocol](const std::string& protocol) {
        ++callbackCount;
        selectedProtocol = protocol;
    });

    result.expectEqual(0, callbackCount, "status waits for upgrade to return");
    result.expectTrue(connection.written.starts_with("HTTP/1.1 500 "), "HTTP 500 was sent before status notification");
    tests::support::dispatchTick();
    result.expectEqual(1, callbackCount, "missing upgrade request invokes the status callback exactly once");
    result.expectTrue(selectedProtocol.empty(), "missing upgrade request reports no selected protocol");
    result.expectEqual(500, response->statusCode, "missing upgrade request reports HTTP 500");
    result.expectTrue(response->header("Connection") == "close", "missing upgrade request closes the HTTP response connection");
    result.expectTrue(connection.getSocketContext() == nullptr,
                      "missing upgrade request creates no SocketContextUpgrade and performs no context switch");

    const auto records = capture.finish();
    int errorRecordCount = 0;
    int factoryDiagnosticCount = 0;
    bool errorIdentityMatches = false;
    for (const auto& record : records) {
        const std::string message = record.value("message", "");
        if (message == "Upgrade request has gone away") {
            ++errorRecordCount;
            errorIdentityMatches = record.value("level", "") == "error" && record.value("origin", "") == "framework" &&
                                   record.value("boundary", "") == "connection" && record.value("component", "") == "web.http.server" &&
                                   record.value("role", "") == "server" && record.value("instance", "") == "http-upgrade-server" &&
                                   record.value("connection", "") == "314";
        }
        if (message.find("SocketContextUpgrade") != std::string::npos || message.find("upgrade plugin") != std::string::npos) {
            ++factoryDiagnosticCount;
        }
    }
    result.expectEqual(1, errorRecordCount, "missing upgrade request emits one error diagnostic");
    result.expectTrue(errorIdentityMatches, "missing upgrade request error uses the bound HTTP server connection identity");
    result.expectEqual(0, factoryDiagnosticCount, "missing upgrade request performs no upgrade factory selection or creation");

    core::SNodeC::free();
    return result.processResult();
}
