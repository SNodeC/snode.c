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

#include "core/DescriptorEventPublisher.h"

#include "core/DescriptorEventReceiver.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/Logger.h"
#include "utils/PreserveErrno.h"
#include "utils/Timeval.h"

#include <algorithm>
#include <cerrno>
#include <memory>
#include <tuple>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core {

    DescriptorEventPublisher::DescriptorEventPublisher(std::string name)
        : name(std::move(name)) {
    }

    DescriptorEventPublisher::~DescriptorEventPublisher() {
    }

    bool DescriptorEventPublisher::enable(DescriptorEventReceiver* descriptorEventReceiver) {
        const int fd = descriptorEventReceiver->getRegisteredFd();

        decltype(observedEventReceiverLists)::iterator eventReceivers = observedEventReceiverLists.end();
        bool inserted = false;
        try {
            std::tie(eventReceivers, inserted) = observedEventReceiverLists.try_emplace(fd);
            eventReceivers->second.push_front(descriptorEventReceiver);
        } catch (...) {
            if (inserted && eventReceivers != observedEventReceiverLists.end()) {
                observedEventReceiverLists.erase(eventReceivers);
            }

            errno = ENOMEM;

            return false;
        }

        bool registered = false;
        try {
            registered = muxAdd(descriptorEventReceiver);
        } catch (...) {
            errno = ENOMEM;
        }

        if (!registered) {
            eventReceivers->second.pop_front();
            if (eventReceivers->second.empty()) {
                observedEventReceiverLists.erase(eventReceivers);
            }

            if (errno == 0) {
                errno = EIO;
            }

            return false;
        }

        if (descriptorEventReceiver->isSuspended()) {
            muxOff(descriptorEventReceiver);
        }

        descriptorEventReceiver->setEnabled(utils::Timeval::currentTime());

        return true;
    }

    void DescriptorEventPublisher::disable(DescriptorEventReceiver* descriptorEventReceiver) {
        const int fd = descriptorEventReceiver->getRegisteredFd();

        dirtyEventReceiverLists[&observedEventReceiverLists[fd]].push_back(descriptorEventReceiver);
    }

    void DescriptorEventPublisher::suspend(DescriptorEventReceiver* descriptorEventReceiver) {
        if (isActive(descriptorEventReceiver)) {
            muxOff(descriptorEventReceiver);
        }
    }

    bool DescriptorEventPublisher::resume(DescriptorEventReceiver* descriptorEventReceiver) {
        bool resumed = false;
        if (descriptorEventReceiver->registrationError) {
            errno = *descriptorEventReceiver->registrationError;
        } else {
            resumed = !isActive(descriptorEventReceiver) || muxOn(descriptorEventReceiver);
            if (!resumed) {
                const int error = errno != 0 ? errno : EIO;
                errno = error;
                const utils::PreserveErrno preserveErrno;
                muxOff(descriptorEventReceiver);
                descriptorEventReceiver->log().sysError(logger::LogLevel::Error, error, "{} descriptor registration failed", getName());
                descriptorEventReceiver->deferRegistrationError(error);
            }
        }

        return resumed;
    }

    bool DescriptorEventPublisher::isObserved(const DescriptorEventReceiver* descriptorEventReceiver) const {
        const auto it = observedEventReceiverLists.find(descriptorEventReceiver->getRegisteredFd());
        return it != observedEventReceiverLists.end() &&
               std::find(it->second.begin(), it->second.end(), descriptorEventReceiver) != it->second.end();
    }

    bool DescriptorEventPublisher::isActive(const DescriptorEventReceiver* descriptorEventReceiver) const {
        // Only the front receiver of a descriptor owns its multiplexer entry. A shadowed receiver
        // only records its suspended state; releaseDisabledEvents() applies it when the receiver
        // becomes the front again.
        const auto eventReceivers = observedEventReceiverLists.find(descriptorEventReceiver->getRegisteredFd());

        return eventReceivers != observedEventReceiverLists.end() && eventReceivers->second.front() == descriptorEventReceiver;
    }

    void DescriptorEventPublisher::checkTimedOutEvents(const utils::Timeval& currentTime) {
        for (auto& [fd, eventReceivers] : observedEventReceiverLists) {
            eventReceivers.front()->checkTimeout(currentTime);
        }
    }

    void DescriptorEventPublisher::releaseDisabledEvents(const utils::Timeval& currentTime) {
        if (!dirtyEventReceiverLists.empty()) {
            auto pending = std::exchange(dirtyEventReceiverLists, {});

            for (auto& [dirtyDescriptEventReceiverList, disabledDescriptorEventReceivers] : pending) {
                for (DescriptorEventReceiver* disabledDescriptorEventReceiver : disabledDescriptorEventReceivers) {
                    const bool wasFront = dirtyDescriptEventReceiverList->front() == disabledDescriptorEventReceiver;
                    dirtyDescriptEventReceiverList->remove(disabledDescriptorEventReceiver);

                    if (dirtyDescriptEventReceiverList->empty()) {
                        const int fd = disabledDescriptorEventReceiver->getRegisteredFd();

                        muxDel(fd);
                        observedEventReceiverLists.erase(fd);
                    } else if (wasFront) {
                        DescriptorEventReceiver* activeDescriptorEventReceiver = dirtyDescriptEventReceiverList->front();
                        if (activeDescriptorEventReceiver->isEnabled() && !activeDescriptorEventReceiver->isSuspended()) {
                            if (resume(activeDescriptorEventReceiver) &&
                                activeDescriptorEventReceiver->timeoutMode == DescriptorEventReceiver::TimeoutMode::Readiness) {
                                activeDescriptorEventReceiver->triggered(currentTime);
                            }
                        } else {
                            muxOff(activeDescriptorEventReceiver);
                        }
                    }

                    disabledDescriptorEventReceiver->releasedEvent();
                    disabledDescriptorEventReceiver->setDisabled();
                }
            }
        }
    }

    int DescriptorEventPublisher::getObservedEventReceiverCount() const {
        return static_cast<int>(observedEventReceiverLists.size());
    }

    int DescriptorEventPublisher::maxFd() const {
        int maxFd = -1;

        if (!observedEventReceiverLists.empty()) {
            maxFd = observedEventReceiverLists.rbegin()->first;
        }

        return maxFd;
    }

    utils::Timeval DescriptorEventPublisher::getNextTimeout(const utils::Timeval& currentTime) const {
        utils::Timeval nextTimeout = DescriptorEventReceiver::TIMEOUT::MAX;

        if (dirtyEventReceiverLists.empty()) {
            for (const auto& [fd, eventReceivers] : observedEventReceiverLists) {
                nextTimeout = std::min(eventReceivers.front()->getDeadline(), nextTimeout);
            }
            if (!observedEventReceiverLists.empty() && nextTimeout != DescriptorEventReceiver::TIMEOUT::MAX) {
                nextTimeout -= currentTime;
            }
        } else {
            nextTimeout = DescriptorEventReceiver::TIMEOUT::DISABLE;
        }

        return nextTimeout;
    }

    void DescriptorEventPublisher::shutdown(const ShutdownContext& context) {
        for (auto& [fd, eventReceivers] : observedEventReceiverLists) {
            for (DescriptorEventReceiver* eventReceiver : eventReceivers) {
                if (eventReceiver->isEnabled()) {
                    eventReceiver->notifyShutdown(context);
                }
            }
        }
    }

    void DescriptorEventPublisher::disable() {
        for (auto& [fd, eventReceivers] : observedEventReceiverLists) {
            for (DescriptorEventReceiver* eventReceiver : eventReceivers) {
                if (eventReceiver->isEnabled()) {
                    eventReceiver->disable();
                }
            }
        }
    }

    const std::string& DescriptorEventPublisher::getName() const {
        return name;
    }

} // namespace core
