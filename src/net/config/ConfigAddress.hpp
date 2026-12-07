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

#ifndef NET_CONFIG_CONFIGADDRESS_HPP
#define NET_CONFIG_CONFIGADDRESS_HPP

#include "core/EventReceiver.h"
#include "core/State.h"
#include "core/socket/State.h"
#include "net/config/ConfigAddress.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace net::config {

    template <typename SocketAddress>
    ConfigAddress<SocketAddress>::ConfigAddress(ConfigInstance* instance,
                                                const std::string& addressOptionName,
                                                const std::string& addressOptionDescription)
        : Super(instance, addressOptionName, addressOptionDescription) {
    }

    template <typename SocketAddress>
    ConfigAddress<SocketAddress>::ConfigAddress(net::config::ConfigSection* section)
        : Super(section) {
    }

    template <typename SocketAddress>
    SocketAddress ConfigAddress<SocketAddress>::getSocketAddress() const {
        return cache->resolved ? *cache->resolved : configuredAddress();
    }

    template <typename SocketAddress>
    void ConfigAddress<SocketAddress>::resolve(typename SocketAddress::Callback callback) {
        configuredAddress().resolve(std::move(callback));
    }

    template <typename SocketAddress>
    void ConfigAddress<SocketAddress>::getSocketAddress(typename SocketAddress::Callback callback) {
        if (cache->resolved) {
            if (core::eventLoopState() != core::State::STOPPING) {
                core::EventReceiver::atNextTick([generation = std::weak_ptr(cache), callback = std::move(callback)] {
                    if (const auto current = generation.lock(); current && core::eventLoopState() != core::State::STOPPING) {
                        callback(*current->resolved, core::socket::STATE_OK);
                    }
                });
            }
        } else if (const auto pending = cache->pending.lock()) {
            pending->push_back(std::move(callback));
        } else {
            auto callbacks = std::make_shared<Callbacks>();
            callbacks->push_back(std::move(callback));
            cache->pending = callbacks;
            resolve([generation = std::weak_ptr(cache), callbacks](const SocketAddress& address, const auto& state) {
                if (const auto current = generation.lock()) {
                    current->pending.reset();
                    if (state == core::socket::State::OK) {
                        current->resolved = address;
                    }
                }
                for (const auto& notify : *callbacks) {
                    if (!generation.expired() && core::eventLoopState() != core::State::STOPPING) {
                        notify(address, state);
                    }
                }
            });
        }
    }

    template <typename SocketAddress>
    void ConfigAddress<SocketAddress>::renew() {
        cache = std::make_shared<Cache>();
    }

} // namespace net::config

#endif // NET_CONFIG_CONFIGADDRESS_HPP
