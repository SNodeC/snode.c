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

#include "core/multiplexer/epoll/DescriptorEventPublisher.h"

#include "core/DescriptorEventReceiver.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/LogScopeOwner.h"
#include "log/Logger.h"
#include "utils/PreserveErrno.h"

#include <cerrno>
#include <optional>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core::multiplexer::epoll {

    namespace {
        const logger::LogScopeOwner& muxLogScope() {
            static const logger::LogScopeOwner scope(logger::LogOrigin::Framework, logger::LogBoundary::System, "core.mux", "epoll");
            return scope;
        }

        logger::BoundaryLogger muxLog() {
            return muxLogScope().logger(logger::Logger::semanticSink());
        }
    } // namespace

    DescriptorEventPublisher::EPollEvents::EPollEvents(int& epfd, uint32_t events)
        : epfd(epfd)
        , events(events) {
        epfd = core::system::epoll_create1(EPOLL_CLOEXEC);
        if (epfd < 0) {
            const int errnum = errno;
            muxLog().sysError(logger::LogLevel::Error, errnum, "core.mux epoll_create1 failed");
        }
        ePollEvents.resize(1);
    }

    bool DescriptorEventPublisher::EPollEvents::muxAdd(core::DescriptorEventReceiver* eventReceiver, std::size_t count) {
        const int fd = eventReceiver->getRegisteredFd();
        if (count > ePollEvents.size()) {
            ePollEvents.resize(count);
        }
        epoll_event event{events, {eventReceiver}};
        bool registered = core::system::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &event) == 0;
        if (!registered) {
            if (errno == EEXIST) {
                registered = muxMod(fd, events, eventReceiver);
            } else {
                const utils::PreserveErrno preserveErrno;
                muxLog().sysError(logger::LogLevel::Error, errno, "core.mux epoll_ctl ADD failed: fd={}", fd);
            }
        }
        return registered;
    }

    void DescriptorEventPublisher::EPollEvents::muxDel(int fd) {
        const utils::PreserveErrno preserveErrno;
        if (core::system::epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr) != 0 && errno != ENOENT && errno != EBADF) {
            muxLog().sysError(logger::LogLevel::Error, errno, "core.mux epoll_ctl DEL failed: fd={}", fd);
        }
    }

    bool DescriptorEventPublisher::EPollEvents::muxMod(int fd, uint32_t events, core::DescriptorEventReceiver* eventReceiver) const {
        epoll_event ePollEvent{events, {eventReceiver}};
        const bool registered = core::system::epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ePollEvent) == 0;
        if (!registered) {
            const int errnum = errno;
            muxLog().sysError(logger::LogLevel::Error, errnum, "core.mux epoll_ctl MOD failed: fd={}", fd);
            errno = errnum;
        }

        return registered;
    }

    int DescriptorEventPublisher::EPollEvents::getEPFd() const {
        return epfd;
    }

    epoll_event* DescriptorEventPublisher::EPollEvents::getEvents() {
        return ePollEvents.data();
    }

    DescriptorEventPublisher::DescriptorEventPublisher(const std::string& name, int& epfd, uint32_t events, uint32_t revents)
        : core::DescriptorEventPublisher(name)
        , ePollEvents(epfd, events)
        , revents(revents) {
    }

    bool DescriptorEventPublisher::muxAdd(core::DescriptorEventReceiver* eventReceiver) {
        return ePollEvents.muxAdd(eventReceiver, static_cast<std::size_t>(getObservedEventReceiverCount()));
    }

    void DescriptorEventPublisher::muxDel(int fd) {
        ePollEvents.muxDel(fd);
    }

    bool DescriptorEventPublisher::muxOn(core::DescriptorEventReceiver* eventReceiver) {
        return ePollEvents.muxMod(eventReceiver->getRegisteredFd(), ePollEvents.events, eventReceiver);
    }

    void DescriptorEventPublisher::muxOff(core::DescriptorEventReceiver* eventReceiver) {
        const utils::PreserveErrno preserveErrno;
        const int fd = eventReceiver->getRegisteredFd();
        if (!ePollEvents.muxMod(fd, EPOLLONESHOT, nullptr)) {
            muxDel(fd);
        }
    }

    void DescriptorEventPublisher::spanActiveEvents() {
        const int interestCount = getObservedEventReceiverCount();
        if (ePollEvents.getEPFd() < 0 || interestCount == 0) {
            return;
        }

        const int count = core::system::epoll_wait(ePollEvents.getEPFd(), ePollEvents.getEvents(), interestCount, 0);
        if (count < 0) {
            const int errnum = errno;
            if (errnum != EINTR) {
                muxLog().sysError(logger::LogLevel::Error, errnum, "core.mux epoll_wait failed: interestCount={}", interestCount);
            }
            return;
        }

        for (int i = 0; i < count; i++) {
            const epoll_event& ev = ePollEvents.getEvents()[i];
            core::DescriptorEventReceiver* eventReceiver = static_cast<core::DescriptorEventReceiver*>(ev.data.ptr);
            if (eventReceiver != nullptr && (ev.events & revents) != 0) {
                eventCounter++;
                eventReceiver->span();
            }
        }
    }

} // namespace core::multiplexer::epoll
