// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "core/EventLoop.h"
#include "core/eventreceiver/ReadEventReceiver.h"
#include "core/pipe/Pipe.h"
#include "support/SemanticLogCapture.h"
#include "support/TestResult.h"

#include <chrono>
#include <regex>
#include <thread>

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
                                utils::Timeval(scenario == "idle" ? 1.1 : 0.001))
            , scenario(scenario) {
        }

        using ReadEventReceiver::enable;

        void visit(const char* phase) {
            if (scenario == phase) {
                slowTick = core::EventLoop::getTickCounter();
                std::this_thread::sleep_for(1050ms);
            }
        }

        unsigned long slowTick = 0;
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
    } else if (scenario == "release") {
        reader.span();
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

    const std::regex format(
        R"stall(Event loop stall tick=(\d+) phase=(\w+) total_us=(\d+) span_us=(\d+) execute_us=(\d+) timeouts_us=(\d+) release_us=(\d+) slowest_event="([^"]*)" event_us=(\d+))stall");
    int warnings = 0;
    for (const auto& record : capture.finish()) {
        const auto message = record.value("message", std::string{});
        if (message.starts_with("Event loop stall")) {
            ++warnings;
            result.expectTrue(record.value("level", "") == "warn" && record.value("component", "") == "core.event-loop",
                              "stall is an event-loop warning");
            std::smatch fields;
            const bool complete = std::regex_match(message, fields, format);
            result.expectTrue(complete, "warning contains every duration, tick, phase and event name");
            if (complete) {
                result.expectTrue(std::stoul(fields[1]) == reader.slowTick && fields[2] == scenario,
                                  "warning identifies the blocking tick and phase");
                const auto total = std::stoll(fields[3]);
                const auto sum = std::stoll(fields[4]) + std::stoll(fields[5]) + std::stoll(fields[6]) + std::stoll(fields[7]);
                result.expectTrue(total >= sum && total - sum <= 3, "four phase durations account for total to microsecond precision");
                const int phaseField = scenario == "execute" ? 5 : scenario == "timeouts" ? 6 : 7;
                result.expectTrue(std::stoll(fields[phaseField]) >= 1000000, "blocking phase exceeds one second");
                if (scenario == "execute") {
                    result.expectTrue(fields[8] == "RequestEvent" && std::stoll(fields[9]) >= 1000000,
                                      "warning names and times the slowest dispatched event");
                }
            }
        }
    }
    result.expectEqual(scenario == "idle" ? 0 : 1, warnings, "exactly one warning per slow work tick, none for idle waiting");
    return result.processResult();
}
