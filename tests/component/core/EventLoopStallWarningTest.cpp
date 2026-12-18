// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/SNodeC.h"
#include "core/pipe/Pipe.h"
#include "log/SemanticLogger.h"
#include "support/SemanticLogCapture.h"
#include "support/TestResult.h"
#include "utils/Timeval.h"

#include <chrono>
#include <compare>
#include <map>
#include <nlohmann/json.hpp>
#include <regex>
#include <string>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    class Reader final : public core::eventreceiver::ReadEventReceiver {
    public:
        explicit Reader(const std::string& scenario)
            : ReadEventReceiver("stall probe",
                                logger::LogScope{logger::LogOrigin::Framework,
                                                 logger::LogBoundary::System,
                                                 "core.event-loop",
                                                 "stall probe",
                                                 logger::LogRole::Unknown,
                                                 {}},
                                utils::Timeval(scenario == "idle" ? 1.1 : 0))
            , scenario(scenario) {
        }

        using ReadEventReceiver::disable;
        using ReadEventReceiver::enable;
        using ReadEventReceiver::setTimeout;

        void visit(const char* phase) {
            if (scenario == phase) {
                std::this_thread::sleep_for(1050ms);
            }
        }

        bool released = false;
        bool timedOut = false;

    private:
        void readEvent() override {
            disable();
        }

        void readTimeout() override {
            timedOut = true;
            visit("timeouts");
            disable();
        }

        void unobservedEvent() override {
            visit("release");
            released = true;
            core::SNodeC::stop();
        }

        const std::string scenario;
    };
} // namespace

int main(int, char** argv) {
    using namespace std::chrono_literals;
    const std::string scenario(argv[1]);
    tests::support::TestResult result;
    tests::support::SemanticLogCapture capture("event-loop-stall-" + scenario);
    capture.initCore("EventLoopStallWarningTest");
    core::pipe::Pipe pipe;
    Reader reader(scenario);
    result.expectTrue(reader.enable(pipe.getReadFd()), "reader registered");
    if (scenario == "execute") {
        // RequestEvent destroys itself before dispatch returns. A fast event follows in the same tick.
        core::EventReceiver::atNextTick([&reader] {
            reader.visit("execute");
        });
        reader.span();
    } else if (scenario == "timeouts") {
        // Make the descriptor timeout due in the same tick as an unrelated, fast RequestEvent.
        reader.setTimeout(0.001);
        std::this_thread::sleep_for(1ms);
        core::EventReceiver::atNextTick([] {
        });
    } else if (scenario == "release") {
        core::EventReceiver::atNextTick([&reader] {
            reader.disable();
        });
    }

    const auto start = std::chrono::steady_clock::now();
    core::SNodeC::start();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    core::SNodeC::free();
    result.expectTrue(reader.released, "reader reached its release callback");
    result.expectTrue(reader.timedOut == (scenario == "timeouts" || scenario == "idle"),
                      "descriptor timeout fired only in the timeout cases");
    if (scenario == "idle") {
        result.expectTrue(elapsed > 1s, "the loop waited for the descriptor longer than the warning threshold");
    }

    const std::regex format(R"stall(Event loop blocked for (\d+) ms; slowest event "([^"]*)" took (\d+) ms)stall");
    int warnings = 0;
    for (const auto& record : capture.finish()) {
        if (record.value("component", "") == "core.event-loop" && record.value("level", "") == "warn") {
            ++warnings;
            const auto message = record.value("message", std::string{});
            std::smatch fields;
            const bool complete = std::regex_match(message, fields, format);
            result.expectTrue(complete, "warning reports total work time and the slowest dispatched event");
            if (complete) {
                const auto workMs = std::stoll(fields[1]);
                const auto eventMs = std::stoll(fields[3]);
                result.expectTrue(fields[2] == "RequestEvent", "warning names the dispatched request");
                result.expectTrue(workMs >= 1000 && workMs >= eventMs, "blocked time exceeds the threshold and covers dispatch");
                result.expectTrue(scenario == "execute" ? eventMs >= 1000 : workMs - eventMs >= 1000,
                                  "only a blocking dispatched event is charged the stall duration");
            }
        }
    }
    result.expectEqual(scenario == "idle" ? 0 : 1, warnings, "exactly one warning per slow work tick, none for idle waiting");
    return result.processResult();
}
