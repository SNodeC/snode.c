// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "core/SNodeC.h"
#include "net/config/ConfigInstance.h"
#include "tests/support/TestResult.h"
#include "web/http/client/SocketContextFactory.h"
#include "web/http/server/SocketContextFactory.h"

#include <functional>
#include <string>
#include <utility>

namespace web::http::server {
    class Response;
} // namespace web::http::server

namespace web::http::client {
    class MasterRequest;
} // namespace web::http::client

namespace {
    class Config final : public net::config::ConfigInstance {
    public:
        Config()
            : ConfigInstance("callback-ownership", Role::CLIENT) {
        }
        ~Config() override = default;
    };

    struct Capture {
        std::shared_ptr<int> lifetime;
        std::string payload = std::string(4096, 'x');
        int* copies;

        Capture(std::shared_ptr<int> lifetime, int& copies)
            : lifetime(std::move(lifetime))
            , copies(&copies) {
        }
        Capture(const Capture& other)
            : lifetime(other.lifetime)
            , payload(other.payload)
            , copies(other.copies) {
            ++*copies;
        }
        Capture(Capture&&) noexcept = default;

        void operator()(const std::shared_ptr<web::http::client::MasterRequest>&) const {
        }
        void operator()(const std::shared_ptr<web::http::server::Request>&, const std::shared_ptr<web::http::server::Response>&) const {
        }
    };
} // namespace

int main() {
    tests::support::TestResult result;
    char name[] = "http-callback-ownership";
    char quiet[] = "--quiet";
    char* arguments[] = {name, quiet, nullptr};
    core::SNodeC::init(2, arguments);
    {
        Config config;
        int copies = 0;
        auto lifetime = std::make_shared<int>(1);
        std::weak_ptr<int> weak = lifetime;
        using ClientCallback = std::function<void(const std::shared_ptr<web::http::client::MasterRequest>&)>;
        ClientCallback connected = Capture(lifetime, copies);
        ClientCallback disconnected = Capture(lifetime, copies);
        copies = 0;
        {
            web::http::client::SocketContextFactory factory(
                std::move(connected), std::move(disconnected), [&]() -> net::config::ConfigInstance& {
                    return config;
                });
            connected = nullptr;
            disconnected = nullptr;
            lifetime.reset();
            result.expectEqual(0, copies, "client factory consumes owned callbacks without cloning their payloads");
            result.expectTrue(!weak.expired(), "client factory retains callbacks after the caller releases them");
        }
        result.expectTrue(weak.expired(), "client callback captures end with factory ownership");
        ClientCallback borrowed = Capture(std::make_shared<int>(2), copies);
        copies = 0;
        web::http::client::SocketContextFactory factory(borrowed, borrowed, [&]() -> net::config::ConfigInstance& {
            return config;
        });
        result.expectEqual(2, copies, "client factory preserves independent ownership when callbacks are borrowed");
        result.expectTrue(static_cast<bool>(borrowed), "client factory leaves borrowed callbacks callable");
    }
    {
        int copies = 0;
        using ServerCallback =
            std::function<void(const std::shared_ptr<web::http::server::Request>&, const std::shared_ptr<web::http::server::Response>&)>;
        auto lifetime = std::make_shared<int>(3);
        std::weak_ptr<int> weak = lifetime;
        ServerCallback ready = Capture(lifetime, copies);
        copies = 0;
        {
            web::http::server::SocketContextFactory factory(std::move(ready));
            ready = nullptr;
            lifetime.reset();
            result.expectEqual(0, copies, "server factory consumes an owned callback without cloning its payload");
            result.expectTrue(!weak.expired(), "server factory retains its callback after the caller releases it");
        }
        result.expectTrue(weak.expired(), "server callback captures end with factory ownership");
        ServerCallback borrowed = Capture(std::make_shared<int>(4), copies);
        copies = 0;
        web::http::server::SocketContextFactory factory(borrowed);
        result.expectEqual(1, copies, "server factory copies a borrowed callback once");
        result.expectTrue(static_cast<bool>(borrowed), "server factory leaves the borrowed callback callable");
    }
    core::SNodeC::free();
    return result.processResult();
}
