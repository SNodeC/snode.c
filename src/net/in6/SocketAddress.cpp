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

#include "net/in6/SocketAddress.h"

#include "core/socket/State.h"
#include "net/SocketAddress.hpp"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <cstring>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace net::in6 {

    SocketAddress::SocketAddress()
        : Super(AF_INET6) {
    }

    SocketAddress::SocketAddress(const std::string& ipOrHostname)
        : SocketAddress() {
        setHost(ipOrHostname);
    }

    SocketAddress::SocketAddress(uint16_t port)
        : SocketAddress() {
        setPort(port);
    }

    SocketAddress::SocketAddress(const std::string& ipOrHostname, uint16_t port)
        : SocketAddress() {
        setHost(ipOrHostname);
        setPort(port);
    }

    SocketAddress::SocketAddress(const SockAddr& native, SockLen length)
        : Super(native, length) {
        // The resolver receives the complete native structure, independently of its stored length.
        if (native.sin6_family != AF_INET && (native.sin6_family != AF_INET6 || sizeof(native) < sizeof(sockaddr_in6))) {
            throw BadSocketAddress(core::socket::STATE_FATAL, gai_strerror(EAI_FAMILY), EAI_FAMILY);
        }
        host = net::in::SocketAddrInfo::numeric(reinterpret_cast<const sockaddr&>(native));
        port = ntohs(native.sin6_port);
    }

    void SocketAddress::resolve(Callback callback, Hints hints) const {
        net::in::SocketAddrInfo::forward(
            host, port, AF_INET6, hints, [address = *this, callback = std::move(callback)](net::in::SocketAddrInfo::Result result) mutable {
                if (!result.error) {
                    address.candidates = std::make_shared<const std::vector<sockaddr_storage>>(std::move(result.addresses));
                    address.candidateIndex = 0;
                    std::memcpy(&address.sockAddr, &address.candidates->front(), sizeof(address.sockAddr));
                    address.canonName = std::move(result.name);
                }
                callback(address, result.state(result.error ? address.toString(false) + ": " : std::string{}));
            });
    }

    void SocketAddress::resolve(const SockAddr& native, SockLen length, bool reverseLookup, Callback callback) {
        SocketAddress address;
        core::socket::State state = core::socket::STATE_OK;
        try {
            address = SocketAddress(native, length);
        } catch (const BadSocketAddress& error) {
            state = core::socket::STATE(error.getState(), error.getErrnum(), error.what());
        }

        if (state == core::socket::State::OK && reverseLookup) {
            net::in::SocketAddrInfo::reverse(
                reinterpret_cast<const sockaddr&>(native),
                sizeof(native),
                [address = std::move(address), callback = std::move(callback)](net::in::SocketAddrInfo::Result result) mutable {
                    if (!result.error) {
                        address.host = std::move(result.name);
                    }
                    callback(address, core::socket::STATE_OK);
                });
        } else {
            net::detail::deliverResolved(std::move(address), std::move(state), std::move(callback));
        }
    }

    SocketAddress& SocketAddress::setHost(const std::string& ipOrHostname) {
        this->host = ipOrHostname;

        return *this;
    }

    std::string SocketAddress::getHost() const {
        return host;
    }

    SocketAddress& SocketAddress::setPort(uint16_t port) {
        this->port = port;

        return *this;
    }

    uint16_t SocketAddress::getPort() const {
        return port;
    }

    std::string SocketAddress::getCanonName() const {
        return canonName;
    }

    std::string SocketAddress::toString(bool expanded) const {
        return (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port) +
               (expanded && !canonName.empty() ? " (" + SocketAddress(sockAddr, sockAddrLen).toString(false) + ")" : "");
    }

    bool SocketAddress::useNext() {
        const bool available = candidates && candidateIndex + 1 < candidates->size();
        if (available) {
            ++candidateIndex;
            std::memcpy(&sockAddr, &(*candidates)[candidateIndex], sizeof(sockAddr));
        }
        return available;
    }

} // namespace net::in6

template class net::SocketAddress<sockaddr_in6>;
