/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/*
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "core/EventMultiplexer.h"

#include "core/DescriptorEventPublisher.h"
#include "core/DescriptorEventReceiver.h"
#include "core/DynamicLoader.h"
#include "core/EventLoop.h"
#include "core/TimerEventPublisher.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "utils/Timeval.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <numeric>
#include <string>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core {

    struct EventMultiplexer::TimedEvent {
        std::chrono::nanoseconds executeStart;
        std::chrono::nanoseconds executeEnd = executeStart;
        std::string name{"<none>"};
        std::chrono::nanoseconds duration{};
    };

    namespace {
        std::chrono::nanoseconds monotonicTime() {
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            return std::chrono::seconds(now.tv_sec) + std::chrono::nanoseconds(now.tv_nsec);
        }
    } // namespace

    core::EventMultiplexer::EventMultiplexer(DescriptorEventPublisher* readDescriptorEventPublisher,
                                             DescriptorEventPublisher* writeDescriptorEventPublisher,
                                             DescriptorEventPublisher* exceptionDescriptorEventPublisher)
        : descriptorEventPublishers{readDescriptorEventPublisher, writeDescriptorEventPublisher, exceptionDescriptorEventPublisher}
        , timerEventPublisher(new core::TimerEventPublisher()) {
    }

    EventMultiplexer::~EventMultiplexer() {
        for (const DescriptorEventPublisher* descriptorEventPublisher : descriptorEventPublishers) {
            delete descriptorEventPublisher;
        }
        delete timerEventPublisher;
    }

    DescriptorEventPublisher& EventMultiplexer::getDescriptorEventPublisher(DISP_TYPE dispType) {
        return *descriptorEventPublishers[dispType];
    }

    core::TimerEventPublisher& EventMultiplexer::getTimerEventPublisher() {
        return *timerEventPublisher;
    }

    void EventMultiplexer::span(Event* event) {
        eventQueue.insert(event);
    }

    void EventMultiplexer::relax(Event* event) {
        eventQueue.remove(event);
    }

    TickStatus EventMultiplexer::tick(const utils::Timeval& tickTimeOut, const sigset_t& sigMask) {
        const utils::Timeval currentTime = utils::Timeval::currentTime();

        int activeDescriptorCount = 0;

        const TickStatus tickStatus = waitForEvents(tickTimeOut, currentTime, sigMask, activeDescriptorCount);

        if (tickStatus == TickStatus::SUCCESS) {
            const auto start = monotonicTime();
            spanActiveEvents(currentTime, activeDescriptorCount);
            const TimedEvent slowest = executeEventQueue(currentTime);
            checkTimedOutEvents(currentTime);
            const auto timeoutsChecked = monotonicTime();
            releaseExpiredResources(currentTime);
            const auto released = monotonicTime();

            if (released - start > std::chrono::seconds(1)) {
                constexpr std::array phases{"span", "execute", "timeouts", "release"};
                const std::array durations{slowest.executeStart - start,
                                           slowest.executeEnd - slowest.executeStart,
                                           timeoutsChecked - slowest.executeEnd,
                                           released - timeoutsChecked};
                const auto longest = static_cast<std::size_t>(std::max_element(durations.begin(), durations.end()) - durations.begin());
                const auto us = [](std::chrono::nanoseconds duration) {
                    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
                };
                EventLoop::instance().log().warn("Event loop stall tick={} phase={} total_us={} span_us={} execute_us={} "
                                                 "timeouts_us={} release_us={} slowest_event=\"{}\" event_us={}",
                                                 EventLoop::getTickCounter(),
                                                 phases[longest],
                                                 us(released - start),
                                                 us(durations[0]),
                                                 us(durations[1]),
                                                 us(durations[2]),
                                                 us(durations[3]),
                                                 slowest.name,
                                                 us(slowest.duration));
            }
        }

        return tickStatus;
    }

    void EventMultiplexer::shutdown(const ShutdownContext& context) {
        for (DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
            descriptorEventPublisher->shutdown(context);
        }
        timerEventPublisher->stop();

        releaseExpiredResources(utils::Timeval::currentTime());
    }

    void EventMultiplexer::terminate() {
        for (DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
            descriptorEventPublisher->disable();
        }
        timerEventPublisher->stop();

        releaseExpiredResources(utils::Timeval::currentTime());
    }

    void EventMultiplexer::clearEventQueue() {
        eventQueue.clear();
    }

    bool EventMultiplexer::hasPendingResources() {
        return observedEventReceiverCount() > 0 || !timerEventPublisher->empty() || !eventQueue.empty();
    }

    TickStatus EventMultiplexer::waitForEvents(const utils::Timeval& tickTimeOut,
                                               const utils::Timeval& currentTime,
                                               const sigset_t& sigMask,
                                               int& activeDescriptorCount) {
        TickStatus tickStatus = TickStatus::SUCCESS;

        if (hasPendingResources()) {
            utils::Timeval nextTimeout = std::min(getNextTimeout(currentTime), tickTimeOut);

            activeDescriptorCount = monitorDescriptors(nextTimeout, sigMask);

            if (activeDescriptorCount < 0) {
                if (errno == EINTR) {
                    tickStatus = TickStatus::INTERRUPTED;
                } else {
                    tickStatus = TickStatus::TRACE;
                }
            }
        } else {
            tickStatus = TickStatus::NOOBSERVER;
        }

        return tickStatus;
    }

    void EventMultiplexer::spanActiveEvents(const utils::Timeval& currentTime, int activeDescriptorCount) {
        timerEventPublisher->spanActiveEvents(currentTime);
        spanActiveEvents(activeDescriptorCount);
    }

    EventMultiplexer::TimedEvent EventMultiplexer::executeEventQueue(const utils::Timeval& currentTime) {
        return eventQueue.execute(currentTime);
    }

    void EventMultiplexer::checkTimedOutEvents(const utils::Timeval& currentTime) {
        for (DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
            descriptorEventPublisher->checkTimedOutEvents(currentTime);
        }
    }

    void EventMultiplexer::releaseExpiredResources(const utils::Timeval& currentTime) {
        for (DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
            descriptorEventPublisher->releaseDisabledEvents(currentTime);
        }
        timerEventPublisher->unobserveDisableEvents();
        DynamicLoader::execDlCloseDeleyed();
    }

    utils::Timeval EventMultiplexer::getNextTimeout(const utils::Timeval& currentTime) {
        utils::Timeval nextTimeout = DescriptorEventReceiver::TIMEOUT::MAX;

        if (eventQueue.empty()) {
            for (const DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
                nextTimeout = std::min(descriptorEventPublisher->getNextTimeout(currentTime), nextTimeout);
            }
            nextTimeout = std::min(timerEventPublisher->getNextTimeout(currentTime), nextTimeout);
            nextTimeout = std::max(nextTimeout, utils::Timeval()); // In case nextTimeout is negative
        } else {
            nextTimeout = 0;
        }

        return nextTimeout;
    }

    int EventMultiplexer::observedEventReceiverCount() {
        return std::accumulate(descriptorEventPublishers.begin(),
                               descriptorEventPublishers.end(),
                               0,
                               [](int count, const DescriptorEventPublisher* descriptorEventPublisher) -> int {
                                   return count + descriptorEventPublisher->getObservedEventReceiverCount();
                               });
    }

    int EventMultiplexer::maxFd() {
        return std::accumulate(descriptorEventPublishers.begin(),
                               descriptorEventPublishers.end(),
                               -1,
                               [](int maxFd, const DescriptorEventPublisher* descriptorEventPublisher) -> int {
                                   return std::max(descriptorEventPublisher->maxFd(), maxFd);
                               });
    }

    EventMultiplexer::EventQueue::EventQueue()
        : executeQueue(new std::list<Event*>())
        , publishQueue(new std::list<Event*>()) {
    }

    EventMultiplexer::EventQueue::~EventQueue() {
        delete executeQueue;
        delete publishQueue;
    }

    void EventMultiplexer::EventQueue::insert(Event* event) {
        publishQueue->push_back(event); // do not allow two or more same events in one tick
    }

    void EventMultiplexer::EventQueue::remove(Event* event) {
        publishQueue->remove(event); // in case of erase remove the event from the published queue
    }

    EventMultiplexer::TimedEvent EventMultiplexer::EventQueue::execute(const utils::Timeval& currentTime) {
        TimedEvent slowest{monotonicTime()};
        std::swap(executeQueue, publishQueue);

        std::string name;
        for (Event* event : *executeQueue) {
            // Dispatch can destroy the event together with its receiver.
            name = event->getName();
            event->dispatch(currentTime);
            const auto end = monotonicTime();
            const auto duration = end - slowest.executeEnd;
            slowest.executeEnd = end;
            if (duration >= slowest.duration) {
                slowest.name.swap(name);
                slowest.duration = duration;
            }
        }

        executeQueue->clear();
        return slowest;
    }

    bool EventMultiplexer::EventQueue::empty() const {
        return publishQueue->empty();
    }

    void EventMultiplexer::EventQueue::clear() {
        std::swap(executeQueue, publishQueue);

        for (const Event* event : *executeQueue) {
            event->getEventReceiver()->destruct();
        }

        executeQueue->clear();
    }

} // namespace core
