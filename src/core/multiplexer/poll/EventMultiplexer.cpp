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

#include "core/multiplexer/poll/EventMultiplexer.h"

#include "core/DescriptorEventReceiver.h"
#include "core/multiplexer/poll/DescriptorEventPublisher.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/LogScopeOwner.h"
#include "log/Logger.h"
#include "utils/Timeval.h"

#include <array>
#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <optional>
#include <string>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

core::EventMultiplexer& EventMultiplexer() {
    static core::multiplexer::poll::EventMultiplexer eventMultiplexer;

    return eventMultiplexer;
}

namespace core::multiplexer::poll {

    namespace {
        const logger::LogScopeOwner& muxLogScope() {
            static const logger::LogScopeOwner scope(logger::LogOrigin::Framework, logger::LogBoundary::System, "core.mux", "poll");
            return scope;
        }

        logger::BoundaryLogger muxLog() {
            return muxLogScope().logger(logger::Logger::semanticSink());
        }

        void removeInterest(pollfd& slot, int fd, short event) {
            slot.events &= static_cast<short>(~event);
            if (slot.events == 0) {
                // poll reports HUP and ERR even with an empty mask. Complementing also works for fd 0.
                slot.fd = ~fd;
            }
        }
    } // namespace

    PollFdsManager::PollFdsManager() = default;

    bool PollFdsManager::muxAdd(core::DescriptorEventReceiver* eventReceiver, short event) {
        const int fd = eventReceiver->getRegisteredFd();
        int descriptorFlags;
        do {
            descriptorFlags = ::fcntl(fd, F_GETFD);
        } while (descriptorFlags < 0 && errno == EINTR);

        if (descriptorFlags >= 0) {
            const auto [it, inserted] = pollFdIndices.try_emplace(fd, PollFdIndex{pollfds.size(), event});
            if (inserted) {
                try {
                    pollfds.push_back({fd, event, 0});
                } catch (...) {
                    pollFdIndices.erase(it);
                    throw;
                }
            } else {
                it->second.events |= event;
                muxOn(eventReceiver, event);
            }
        }

        return descriptorFlags >= 0;
    }

    void PollFdsManager::muxDel(int fd, short event) {
        const auto it = pollFdIndices.find(fd);
        PollFdIndex& entry = it->second;
        entry.events &= static_cast<short>(~event);
        pollfd& slot = pollfds[entry.index];
        if (entry.events != 0) {
            removeInterest(slot, fd, event);
        } else {
            slot = pollfds.back();
            pollFdIndices.at(slot.fd < 0 ? ~slot.fd : slot.fd).index = entry.index;
            pollfds.pop_back();
            pollFdIndices.erase(it);
        }
    }

    void PollFdsManager::muxOn(const DescriptorEventReceiver* eventReceiver, short event) {
        const int fd = eventReceiver->getRegisteredFd();
        pollfd& slot = pollfds[pollFdIndices.at(fd).index];
        slot.fd = fd;
        slot.events |= event;
    }

    void PollFdsManager::muxOff(const DescriptorEventReceiver* eventReceiver, short event) {
        const int fd = eventReceiver->getRegisteredFd();
        removeInterest(pollfds[pollFdIndices.at(fd).index], fd, event);
    }

    pollfd* PollFdsManager::getEvents() {
        return pollfds.data();
    }

    const PollFdsManager::pollfdindex_map& PollFdsManager::getPollFdIndices() const {
        return pollFdIndices;
    }

    nfds_t PollFdsManager::getCurrentSize() const {
        return pollfds.size();
    }

    EventMultiplexer::EventMultiplexer()
        : core::EventMultiplexer(new core::multiplexer::poll::DescriptorEventPublisher("READ", //
                                                                                       pollFdsManager,
                                                                                       POLLIN,
                                                                                       POLLIN | POLLHUP | POLLRDHUP | POLLERR),
                                 new core::multiplexer::poll::DescriptorEventPublisher("WRITE", //
                                                                                       pollFdsManager,
                                                                                       POLLOUT,
                                                                                       POLLOUT | POLLERR | POLLHUP),
                                 new core::multiplexer::poll::DescriptorEventPublisher("EXCEPT", //
                                                                                       pollFdsManager,
                                                                                       POLLPRI,
                                                                                       POLLPRI)) {
        muxLog().debug("Core::multiplexer: poll");
    }

    int EventMultiplexer::monitorDescriptors(utils::Timeval& tickTimeOut, const sigset_t& sigMask) {
        const timespec timeSpec = tickTimeOut.getTimespec();

        return core::system::ppoll(pollFdsManager.getEvents(), pollFdsManager.getCurrentSize(), &timeSpec, &sigMask);
    }

    void EventMultiplexer::spanActiveEvents(int activeDescriptorCount) {
        if (activeDescriptorCount > 0) {
            for (core::DescriptorEventPublisher* const descriptorEventPublisher : descriptorEventPublishers) {
                descriptorEventPublisher->spanActiveEvents();
            }
        }
    }

} // namespace core::multiplexer::poll
