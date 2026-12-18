// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "core/EventReceiver.h"
#include "core/SNodeC.h"
#include "support/TestResult.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    using core::EventReceiver;
    using DuringStopping = EventReceiver::DuringStopping;
    tests::support::TestResult test;
    core::SNodeC::init(argc, argv);

    std::vector<std::string_view> calls;
    const auto record = [&](std::string_view name) {
        return [&calls, name] {
            calls.push_back(name);
        };
    };
    const auto live = std::make_shared<int>();
    auto retiring = std::make_shared<int>();
    EventReceiver::atNextTick(record("normal"));
    EventReceiver::atNextTick(live, record("owned"));
    EventReceiver::atNextTick(retiring, record("expired"));
    EventReceiver::atNextTick(retiring, record("expired run"), DuringStopping::Run);
    retiring.reset();

    EventReceiver::atNextTick([&] {
        test.expectTrue(calls == std::vector<std::string_view>{"normal", "owned"},
                        "each live callback ran once while the loop was running");
        core::SNodeC::stop();
        const std::weak_ptr<const void> expired;
        std::weak_ptr<const void> captured;
        {
            const auto payload = std::make_shared<int>();
            captured = payload;
            const auto rejected = [payload, &calls] {
                calls.push_back("drop at submission");
            };
            EventReceiver::atNextTick(rejected);
            EventReceiver::atNextTick(live, rejected);
            EventReceiver::atNextTick(expired, rejected, DuringStopping::Run);
        }
        test.expectTrue(captured.expired(), "work rejected at submission retains no callback");
        EventReceiver::atNextTick(record("drain new"), DuringStopping::Run);
        EventReceiver::atNextTick(live, record("drain new owned"), DuringStopping::Run);
        EventReceiver::atNextTick(captured, record("owner expired during shutdown"), DuringStopping::Run);
    });
    EventReceiver::atNextTick(record("drop at delivery"));
    EventReceiver::atNextTick(live, record("owned drop at delivery"));
    EventReceiver::atNextTick(record("drain queued"), DuringStopping::Run);
    EventReceiver::atNextTick(live, record("drain queued owned"), DuringStopping::Run);
    test.expectTrue(calls.empty(), "submission is asynchronous for both overloads");
    core::SNodeC::start();
    test.expectTrue(
        calls == std::vector<std::string_view>{"normal", "owned", "drain queued", "drain queued owned", "drain new", "drain new owned"},
        "shutdown drains only Run work whose owner is still live, in tick order");
    return test.processResult();
}
