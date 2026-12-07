// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#pragma once
#include "net/SocketAddress.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <netdb.h>
#include <netinet/in.h>
#include <string>
#include <vector>

namespace net {
    template <typename Native>
    class InternetAddress final : public SocketAddress<Native> {
        using Super = SocketAddress<Native>;

    public:
        struct Hints {
            int aiFlags = 0;
            int aiSockType = 0;
            int aiProtocol = 0;
        };
        using Callback = std::function<void(InternetAddress, core::socket::State)>;
        InternetAddress();
        explicit InternetAddress(const std::string& host);
        explicit InternetAddress(uint16_t port);
        InternetAddress(const std::string& host, uint16_t port, Hints hints = {});
        InternetAddress(const Native& address, socklen_t length);
        void resolve(Callback callback) const;
        void resolve(Hints options, Callback callback) const;
        const sockaddr& getSockAddr();
        bool useNext() override;
        InternetAddress& setHost(const std::string& value);
        std::string getHost() const;
        InternetAddress& setPort(uint16_t value);
        uint16_t getPort() const;
        std::string getCanonName() const;
        std::string toString(bool expanded = true) const override;
        bool isResolved() const;
        bool isNative() const;

    private:
        bool nativeInput = false;
        Hints hints{};
        std::string host;
        uint16_t port{};
        std::string canonName;
        std::shared_ptr<const std::vector<Native>> candidates;
        std::size_t cursor{};
    };
    extern template class SocketAddress<sockaddr_in>;
    extern template class SocketAddress<sockaddr_in6>;
    extern template class InternetAddress<sockaddr_in>;
    extern template class InternetAddress<sockaddr_in6>;
} // namespace net
