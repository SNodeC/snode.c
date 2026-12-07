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

#ifndef CORE_EVENTLOOP_H
#define CORE_EVENTLOOP_H

#include "core/State.h" // IWYU pragma: export
#include "core/TickStatus.h"
#include "log/LogScopeOwner.h"

namespace core {
    class EventMultiplexer;
    class NameResolver;
} // namespace core

#ifndef DOXYGEN_SHOULD_SKIP_THIS

namespace utils {
    class Timeval;
}

#include <csignal>
#include <memory>
#include <optional>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace core {

    struct CommandLineArguments {
        int argc;
        char** argv;
    };

    CommandLineArguments onInit(int argc, char* argv[]);
    int onExit(int exitCode);

    class EventLoop {
    public:
        EventLoop(const EventLoop& eventLoop) = delete;

        EventLoop& operator=(const EventLoop& eventLoop) = delete;

    private:
        EventLoop();
        ~EventLoop();

    public:
        static EventLoop& instance();

        static unsigned long getTickCounter();
        EventMultiplexer& getEventMultiplexer();
        NameResolver& getNameResolver();

        logger::BoundaryLogger log() const;
        logger::BoundaryLogger log(logger::BoundaryLogger::Sink sink,
                                   logger::LogLevel threshold = logger::LogLevel::Trace,
                                   logger::BoundaryLogger::Clock clock = {}) const;

        static core::State getEventLoopState();

    private:
        // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays, hicpp-avoid-c-arrays, modernize-avoid-c-arrays)
        static bool init(int argc, char* argv[]);
        TickStatus _tick(const utils::Timeval& timeOut);
        static TickStatus tick(const utils::Timeval& timeOut);
        static int start(const utils::Timeval& timeOut);
        static bool reconfigure();
        static void stop();
        static void free();

        static void stoponsig(int sig);

        core::EventMultiplexer& eventMultiplexer;
        std::unique_ptr<NameResolver> resolver;
        logger::LogScopeOwner logScope;
        mutable std::optional<logger::BoundaryLogger> cachedLog_;
        mutable unsigned long cachedLogGeneration_ = 0;

        static volatile std::sig_atomic_t stopsig;

        static unsigned long tickCounter;

        static core::State eventLoopState;

        friend class SNodeC;
    };

} // namespace core

#endif // CORE_EVENTLOOP_H
