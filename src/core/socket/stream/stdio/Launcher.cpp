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

#include "core/socket/stream/stdio/Launcher.h"

#include "core/file/File.h"
#include "core/pipe/Pipe.h"
#include "core/socket/stream/stdio/FlowController.h"
#include "log/SemanticLogger.h"
#include "utils/SubCommand.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <initializer_list>
#include <optional>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#endif

namespace core::socket::stream::stdio {

    namespace {

        int takePipeEnd(core::Descriptor& owner, int fd) {
            int error = 0;
            if (fd < 3) {
                const int relocated = ::fcntl(fd, F_DUPFD_CLOEXEC, 3);
                error = relocated < 0 ? errno : 0;
                ::close(fd);
                fd = relocated;
            }
            owner = fd;

            return error;
        }

        int spawn(pid_t& pid, char* const argv[], core::Descriptor& input, core::Descriptor& output) {
            core::pipe::Pipe toChild;
            core::pipe::Pipe fromChild;
            core::file::File childInput;
            core::file::File childOutput;
            int error = toChild.getError() != 0 ? toChild.getError() : fromChild.getError();
            if (error == 0) {
                error = takePipeEnd(childInput, toChild.releaseReadFd());
            }
            if (error == 0) {
                error = takePipeEnd(childOutput, fromChild.releaseWriteFd());
            }
            if (error == 0) {
                error = takePipeEnd(input, fromChild.releaseReadFd());
            }
            if (error == 0) {
                error = takePipeEnd(output, toChild.releaseWriteFd());
            }
            posix_spawn_file_actions_t actions;
            if (error == 0 && (error = ::posix_spawn_file_actions_init(&actions)) == 0) {
                posix_spawnattr_t attributes;
                error = ::posix_spawnattr_init(&attributes);
                if (error == 0) {
                    sigset_t mask;
                    sigset_t defaults;
                    ::sigemptyset(&mask);
                    ::sigemptyset(&defaults);
                    for (int signal : {SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGCHLD}) {
                        ::sigaddset(&defaults, signal);
                    }
                    error = ::posix_spawn_file_actions_adddup2(&actions, childInput.getFd(), STDIN_FILENO);
                    if (error == 0) {
                        error = ::posix_spawn_file_actions_adddup2(&actions, childOutput.getFd(), STDOUT_FILENO);
                    }
                    if (error == 0) {
                        error = ::posix_spawnattr_setsigmask(&attributes, &mask);
                    }
                    if (error == 0) {
                        error = ::posix_spawnattr_setsigdefault(&attributes, &defaults);
                    }
                    if (error == 0) {
                        error = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
                    }
                    if (error == 0) {
                        error = ::posix_spawnp(&pid, argv[0], &actions, &attributes, argv, environ);
                    }
                    ::posix_spawnattr_destroy(&attributes);
                }
                ::posix_spawn_file_actions_destroy(&actions);
            }

            return error;
        }

    } // namespace

    Launcher::Launcher(const std::shared_ptr<FlowController>& flow, const utils::Timeval& termTimeout, const utils::Timeval& killTimeout)
        : ReadEventReceiver(flow->getInstanceName() + " Launcher",
                            logger::LogScope{logger::LogOrigin::Framework,
                                             logger::LogBoundary::System,
                                             "core.stdio",
                                             flow->getInstanceName(),
                                             logger::LogRole::Unknown,
                                             {}},
                            TIMEOUT::DISABLE)
        , flow(flow)
        , termTimeout(std::max(termTimeout, utils::Timeval{0, 1}))
        , killTimeout(std::max(killTimeout, utils::Timeval{0, 1})) {
    }

    int Launcher::launch(const std::string& command,
                         const std::shared_ptr<FlowController>& flow,
                         const utils::Timeval& termTimeout,
                         const utils::Timeval& killTimeout,
                         core::Descriptor& input,
                         core::Descriptor& output) {
        auto arguments = CLI::detail::split_up(command);
        CLI::detail::remove_quotes(arguments);
        int error = arguments.empty() || arguments.front().empty() ? EINVAL : 0;
        std::vector<char*> argv;
        for (auto& argument : arguments) {
            if (argument.find('\0') != std::string::npos) {
                error = EINVAL;
            }
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);

        if (error == 0) {
            std::unique_ptr<Launcher> launcher(new Launcher(flow, termTimeout, killTimeout));
            pid_t child = -1;
            core::file::File parentRead;
            core::file::File parentWrite;
            error = spawn(child, argv.data(), parentRead, parentWrite);
            if (error == 0) {
                launcher->pid = child;
                flow->childAwaitingReap = launcher.get();
                launcher->pidFd = static_cast<int>(::syscall(SYS_pidfd_open, child, 0));
                if (launcher->pidFd < 0 || !launcher->enable(launcher->pidFd)) {
                    error = errno;
                } else {
                    input = std::move(parentRead);
                    output = std::move(parentWrite);
                    launcher.release(); // The publisher calls unobservedEvent after disable.
                }
            }
        }

        return error;
    }

    Launcher::~Launcher() {
        if (pid > 0 && pidFd < 0) {
            reap(WNOHANG);
        }
        if (pid > 0) {
            signalChild(SIGKILL);
            reap(0);
        }
        if (pidFd >= 0) {
            ::close(pidFd);
        }
    }

    void Launcher::stop() {
        if (pid > 0 && nextSignal == 0) {
            nextSignal = SIGTERM;
            setTimeout(termTimeout);
        }
    }

    void Launcher::readTimeout() {
        signalChild(nextSignal);
        if (nextSignal == SIGTERM) {
            nextSignal = SIGKILL;
            setTimeout(killTimeout);
        } else {
            setTimeout(TIMEOUT::DISABLE);
        }
    }

    void Launcher::signalChild(int signal) const {
        if (pidFd >= 0) {
            ::syscall(SYS_pidfd_send_signal, pidFd, signal, nullptr, 0);
        } else {
            ::kill(pid, signal);
        }
    }

    void Launcher::shutdownEvent(const core::ShutdownContext&) {
        if (pid > 0) {
            if (flow->shutdownWrite) {
                flow->shutdownWrite();
            }
            signalChild(SIGTERM);
            nextSignal = SIGKILL;
            setTimeout(TIMEOUT::DISABLE);
        }
    }

    void Launcher::readEvent() {
        reap(WNOHANG);
        if (pid < 0) {
            disable();
        }
    }

    void Launcher::reap(int options) {
        int status = 0;
        pid_t waited = -1;
        do {
            waited = ::waitpid(pid, &status, options);
        } while (waited < 0 && errno == EINTR);

        if (waited == pid || (waited < 0 && errno == ECHILD)) {
            if (waited == pid) {
                flow->completion->child = Exited{status};
                log().debug("Child {} exited with wait status {}", pid, status);
            } else {
                flow->completion->child = StatusUnavailable{ECHILD};
                log().warn("Child {} wait status unavailable", pid);
            }
            pid = -1;
            flow->childAwaitingReap = nullptr;
            setTimeout(TIMEOUT::DISABLE);
            flow->complete();
        }
    }

    void Launcher::unobservedEvent() {
        delete this;
    }

} // namespace core::socket::stream::stdio
