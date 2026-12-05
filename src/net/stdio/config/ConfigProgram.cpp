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

#include "net/stdio/config/ConfigProgram.h"

#include "net/config/ConfigSection.hpp"
#include "utils/Timeval.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <functional>
#include <stdexcept>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace net::stdio::config {

    ConfigProgram::ConfigProgram(net::config::ConfigInstance* instance)
        : ConfigSection(instance, this)
        , ConfigAddressBase(instance) {
        execOpt =
            addOption(
                "--exec",
                "Program and arguments for direct execution. To use a shell, specify sh -c explicitly. CLI11 interprets bracketed values. "
                "Prefix a space or use test instead of [ for shell conditions.",
                "command",
                CLI::Validator(
                    [](const std::string& command) {
                        auto words = CLI::detail::split_up(command);
                        return words.empty() || CLI::detail::remove_quotes(words.front()).empty() ? std::string("program must not be empty")
                                                                                                  : std::string{};
                    },
                    "PROGRAM"))
                ->multi_option_policy(CLI::MultiOptionPolicy::Throw);
        required(execOpt);
        termTimeoutOpt = addOption("--term-timeout", "Seconds from stop request until SIGTERM", "timeout", 2, CLI::PositiveNumber);
        killTimeoutOpt = addOption("--kill-timeout", "Seconds from SIGTERM until SIGKILL", "timeout", 2, CLI::PositiveNumber);
    }

    ConfigProgram::~ConfigProgram() = default;

    ConfigProgram* ConfigProgram::setExec(const std::vector<std::string>& argv) {
        if (argv.empty()) {
            execOpt->default_str("")->clear();
            required(execOpt);
        } else {
            if (argv.front().empty()) {
                throw std::invalid_argument("--exec program must not be empty");
            }
            const auto command = CLI::detail::join(
                argv,
                [](const std::string& argument) {
                    if (argument.find('\0') != std::string::npos) {
                        throw std::invalid_argument("--exec argument contains NUL");
                    }
                    return '"' + CLI::detail::add_escaped_characters(argument) + '"';
                },
                " ");
            setDefaultValue(execOpt, command);
            required(execOpt, false);
        }

        return this;
    }

    std::string ConfigProgram::getExec() const {
        return execOpt->as<std::string>();
    }

    ConfigProgram* ConfigProgram::setTermTimeout(const utils::Timeval& timeout) {
        setDefaultValue(termTimeoutOpt, timeout.getMsd() / 1000.0);

        return this;
    }

    utils::Timeval ConfigProgram::getTermTimeout() const {
        return termTimeoutOpt->as<double>();
    }

    ConfigProgram* ConfigProgram::setKillTimeout(const utils::Timeval& timeout) {
        setDefaultValue(killTimeoutOpt, timeout.getMsd() / 1000.0);

        return this;
    }

    utils::Timeval ConfigProgram::getKillTimeout() const {
        return killTimeoutOpt->as<double>();
    }

} // namespace net::stdio::config
