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

#include "Stdio.h"

#include "core/Descriptor.h"
#include "core/socket/stream/stdio/DescriptorOwnership.h"
#include "net/stdio/config/ConfigAddress.h"
#include "net/stdio/stream/config/ConfigServer.h"
#include "utils/CLI11.hpp"
#include "utils/Config.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace apps::mcp {

    net::stdio::SocketAddress configureStdio(
        const net::stdio::stream::Server<::mcp::server::SocketContextFactory, ::mcp::server::Server&, ::mcp::server::Config&>& server,
        core::Descriptor& output,
        int& failure) {
        // The host reads protocol frames from the original stdout. Startup diagnostics go to stderr.
        output = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
        if (output.getFd() < 0 || ::dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
            throw std::system_error(errno, std::generic_category(), "preserve MCP protocol stdout");
        }

        // A shared non-terminal console would interleave log records with protocol frames.
        struct stat protocol{};
        struct stat diagnostics{};
        const bool sharedConsole = ::fstat(output.getFd(), &protocol) == 0 && ::fstat(STDERR_FILENO, &diagnostics) == 0 &&
                                   protocol.st_dev == diagnostics.st_dev && protocol.st_ino == diagnostics.st_ino &&
                                   ::isatty(output.getFd()) == 0;
        utils::Config::configRoot.finalCallback([sharedConsole, &failure] {
            if (sharedConsole) {
                auto* quiet = utils::Config::configRoot.getOption("--quiet");
                quiet->clear();
                quiet->add_result("true");
            }

            // The host owns the pipes. Refuse daemon startup silently and reject daemonization on every subsequent parse.
            auto* daemonize = utils::Config::configRoot.getOption("--daemonize");
            if (daemonize->as<bool>()) {
                failure = 1;
            }
            *daemonize->get_validator() = CLI::IsMember({"false"});
        });

        // Activation transfers TAKE descriptors. BORROW and failed activation leave the duplicate with the application.
        server.setOnConnect([&output, config = server.getConfig()](auto*) {
            if (config->Local::getDescriptorOwnership() == net::stdio::config::DescriptorOwnership::TAKE) {
                output = -1;
            }
        });

        return {STDIN_FILENO, output.getFd()};
    }

} // namespace apps::mcp
