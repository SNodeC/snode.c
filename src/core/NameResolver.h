// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <sys/socket.h>
#include <vector>

namespace core {
    class NameResolver {
    public:
        struct Result {
            std::vector<sockaddr_storage> addresses;
            std::string name;
            int error = 0;
            int systemError = 0;
            std::string diagnostic;
        };
        using Callback = std::function<void(Result)>;

        NameResolver();
        ~NameResolver();
        void forward(const std::string& host, unsigned short port, int family, int socketType, int protocol, Callback callback);
        void reverse(const sockaddr& address, socklen_t length, Callback callback);
        static int addressError(int status);
        static void deliver(Callback callback, Result result);

    private:
        class Channel;
        std::unique_ptr<Channel> channel;
    };
} // namespace core
