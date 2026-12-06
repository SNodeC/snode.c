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

#include "utils/Config.h"

#include "utils/Daemon.h"
#include "utils/Formatter.h"
#include "utils/PreserveErrno.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/Logger.h"
#include "log/SemanticLogger.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <grp.h>
#include <iostream>
#include <map>
#include <memory>
#include <pwd.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/types.h>
#include <unistd.h>
#include <unordered_set>
#include <utility>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

#define XSTR(s) STR(s)
#define STR(s) #s

namespace utils::CallForCommandline {
    enum class Mode { REQUIRED, STANDARD, ACTIVE, COMPLETE };
}

namespace utils::config {

    namespace {
        std::string trimAndLower(std::string_view value) {
            const auto begin = value.find_first_not_of(" \t\n\r");
            if (begin == std::string_view::npos) {
                return {};
            }
            const auto end = value.find_last_not_of(" \t\n\r");
            std::string result(value.substr(begin, end - begin + 1));
            std::ranges::transform(result, result.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            return result;
        }

        std::string trim(std::string_view value) {
            const auto begin = value.find_first_not_of(" \t\n\r");
            if (begin == std::string_view::npos) {
                return {};
            }
            const auto end = value.find_last_not_of(" \t\n\r");
            return std::string(value.substr(begin, end - begin + 1));
        }
    } // namespace

    ParsedLogLevel parseLogLevel(std::string_view value) {
        const std::string normalized = trimAndLower(value);
        if (normalized == "0" || normalized == "off") {
            return {0, logger::LogLevel::Off};
        }
        if (normalized == "1" || normalized == "critical") {
            return {1, logger::LogLevel::Critical};
        }
        if (normalized == "2" || normalized == "error") {
            return {2, logger::LogLevel::Error};
        }
        if (normalized == "3" || normalized == "warn" || normalized == "warning") {
            return {3, logger::LogLevel::Warn};
        }
        if (normalized == "4" || normalized == "info") {
            return {4, logger::LogLevel::Info};
        }
        if (normalized == "5" || normalized == "debug") {
            return {5, logger::LogLevel::Debug};
        }
        if (normalized == "6" || normalized == "trace") {
            return {6, logger::LogLevel::Trace};
        }
        throw std::invalid_argument("expected one of 0..6, off, critical, error, warn, warning, info, debug, trace");
    }

    logger::LogManager::Format parseLogFormat(std::string_view value) {
        const std::string normalized = trimAndLower(value);
        if (normalized == "text") {
            return logger::LogManager::Format::Text;
        }
        if (normalized == "json") {
            return logger::LogManager::Format::Json;
        }
        throw std::invalid_argument("expected text or json");
    }

    logger::LogOrigin parseLogOrigin(std::string_view value) {
        const std::string normalized = trimAndLower(value);
        if (normalized == "framework") {
            return logger::LogOrigin::Framework;
        }
        if (normalized == "application") {
            return logger::LogOrigin::Application;
        }
        throw std::invalid_argument("expected framework or application");
    }

    logger::LogBoundary parseLogBoundary(std::string_view value) {
        const std::string normalized = trimAndLower(value);
        if (normalized == "application") {
            return logger::LogBoundary::Application;
        }
        if (normalized == "configuration") {
            return logger::LogBoundary::Configuration;
        }
        if (normalized == "instance") {
            return logger::LogBoundary::Instance;
        }
        if (normalized == "connection") {
            return logger::LogBoundary::Connection;
        }
        if (normalized == "context") {
            return logger::LogBoundary::Context;
        }
        if (normalized == "system") {
            return logger::LogBoundary::System;
        }
        throw std::invalid_argument("expected application, configuration, instance, connection, context, or system");
    }

    std::pair<std::string, logger::LogLevel> parseKeyValueLevel(std::string_view value) {
        const std::size_t separator = value.find('=');
        if (separator == std::string_view::npos) {
            throw std::invalid_argument("expected key=level");
        }
        std::string key = trim(value.substr(0, separator));
        if (key.empty()) {
            throw std::invalid_argument("key must not be empty");
        }
        std::string level = trim(value.substr(separator + 1));
        if (level.empty()) {
            throw std::invalid_argument("level must not be empty");
        }
        return {std::move(key), parseLogLevel(level).semanticLevel};
    }

    std::vector<std::pair<std::string, logger::LogLevel>> parseKeyValueLevelList(std::string_view value) {
        if (trim(value).empty()) {
            throw std::invalid_argument("expected key=level list");
        }

        std::vector<std::pair<std::string, logger::LogLevel>> entries;
        std::size_t begin = 0;
        while (begin <= value.size()) {
            const std::size_t comma = value.find(',', begin);
            const std::string_view item = comma == std::string_view::npos ? value.substr(begin) : value.substr(begin, comma - begin);
            if (trim(item).empty()) {
                throw std::invalid_argument("empty key=level list item");
            }
            entries.push_back(parseKeyValueLevel(item));
            if (comma == std::string_view::npos) {
                break;
            }
            begin = comma + 1;
        }
        return entries;
    }

} // namespace utils::config

namespace utils {

    static CLI::Validator logLevelValidator() {
        return CLI::Validator(
            [](std::string& value) {
                try {
                    value = std::to_string(utils::config::parseLogLevel(value).legacyLevel);
                    return std::string{};
                } catch (const std::exception& e) {
                    return std::string(e.what());
                }
            },
            "LOG_LEVEL");
    }

    static CLI::Validator semanticValidator(const std::function<void(std::string_view)>& parser, std::string name) {
        return CLI::Validator(
            [parser](std::string& value) {
                try {
                    parser(value);
                    return std::string{};
                } catch (const std::exception& e) {
                    return std::string(e.what());
                }
            },
            std::move(name));
    }

    // Escape characters with special meaning in Bash (except whitespace).
    static std::string bash_backslash_escape_no_whitespace(std::string_view s) {
        static const std::unordered_set<char> special{
            '\\', '\'',                                    // quoting/escape
            '`',  '$',                                     // substitution
            '|',  '&',  ';', '<', '>', '(', ')', '{', '}', // operators
            '*',  '?',  '[', ']', '~', '!', '#', '='       // globbing/history/others
        };

        std::string out;
        out.reserve(s.size() * 3);

        for (const char c : s) {
            if (special.contains(c)) {
                out.push_back('\\');
            }
            out.push_back(c);
        }
        return out;
    }

    static void createCommandLineOptions(std::stringstream& out, CLI::App* app, utils::CallForCommandline::Mode mode) {
        const CLI::Option* disabledOpt = app->get_option_no_throw("--disabled");
        const bool disabled = disabledOpt != nullptr ? disabledOpt->as<bool>() : false;
        if (!disabled || mode == utils::CallForCommandline::Mode::COMPLETE) {
            for (const CLI::Option* option : app->get_options()) {
                if (option->get_configurable()) {
                    std::string value;

                    switch (mode) {
                        case utils::CallForCommandline::Mode::STANDARD:
                            if (option->count() > 0) {
                                try {
                                    for (const auto& result : option->reduced_results()) {
                                        value += (!result.empty() ? result : "\"\"") + " ";
                                    }
                                    value.pop_back();
                                } catch (CLI::ParseError& e) {
                                    value = std::string{"<["} + Color::Code::FG_RED + e.get_name() + Color::Code::FG_DEFAULT + "] " +
                                            e.what() + ">";
                                }
                            } else if (option->get_required()) {
                                value = "<REQUIRED>";
                            }
                            break;
                        case utils::CallForCommandline::Mode::REQUIRED:
                            if (option->get_required()) {
                                if (option->count() > 0) {
                                    try {
                                        for (const auto& result : option->reduced_results()) {
                                            value += (!result.empty() ? result : "\"\"") + " ";
                                        }
                                        value.pop_back();
                                    } catch (CLI::ParseError& e) {
                                        value = std::string{"<["} + Color::Code::FG_RED + e.get_name() + Color::Code::FG_DEFAULT + "] " +
                                                e.what() + ">";
                                    }
                                } else {
                                    value = "<REQUIRED>";
                                }
                            }
                            break;
                        case utils::CallForCommandline::Mode::ACTIVE:
                        case utils::CallForCommandline::Mode::COMPLETE:
                            if (option->count() > 0) {
                                try {
                                    for (const auto& result : option->reduced_results()) {
                                        value += (!result.empty() ? result : "\"\"") + " ";
                                    }
                                    value.pop_back();
                                } catch (CLI::ParseError& e) {
                                    value = std::string{"<["} + Color::Code::FG_RED + e.get_name() + Color::Code::FG_DEFAULT + "] " +
                                            e.what() + ">";
                                }
                            } else if (!option->get_default_str().empty()) {
                                value = option->get_default_str();
                            } else if (!option->get_required()) {
                                value = "\"\"";
                            } else {
                                value = "<REQUIRED>";
                            }
                            break;
                    }

                    if (!value.empty()) {
                        if (value.starts_with(std::string{"["}) && value.ends_with("]")) {
                            value = value.substr(1, value.size() - 2);
                        }

                        if (value != "<REQUIRED>" && value != "\"\"" && !value.starts_with("<[")) {
                            value = bash_backslash_escape_no_whitespace(value);
                        }
                        out << "--" << option->get_single_name() << ((option->get_items_expected_max() == 0) ? "=" : " ") << value << " ";
                    }
                }
            }
        } else if (disabledOpt->get_default_str() == "false") {
            out << "--disabled=true ";
        }
    }

    static std::string createCommandLineOptions(CLI::App* app, utils::CallForCommandline::Mode mode) {
        std::stringstream out;

        createCommandLineOptions(out, app, mode);

        std::string optionString = out.str();
        if (!optionString.empty() && optionString.back() == ' ') {
            optionString.pop_back();
        }

        return optionString;
    }

    static void createCommandLineTemplate(std::stringstream& out, CLI::App* app, utils::CallForCommandline::Mode mode);

    static std::string createCommandLineSubcommands(CLI::App* app, utils::CallForCommandline::Mode mode) {
        std::stringstream out;

        const CLI::Option* disabledOpt = app->get_option_no_throw("--disabled");
        if (disabledOpt == nullptr || !disabledOpt->as<bool>() || mode == utils::CallForCommandline::Mode::COMPLETE) {
            for (CLI::App* subcommand : app->get_subcommands({})) {
                if (!subcommand->get_name().empty()) {
                    createCommandLineTemplate(out, subcommand, mode);
                }
            }
        }

        return std::move(out).str();
    }

    static void createCommandLineTemplate(std::stringstream& out, CLI::App* app, utils::CallForCommandline::Mode mode) {
        std::string outString;

        outString = createCommandLineOptions(app, mode);
        if (!outString.empty()) {
            outString += " ";
        }

        outString += createCommandLineSubcommands(app, mode);

        if (!outString.empty()) {
            out << app->get_name() << " " << outString;
        }
    }

    static std::string createCommandLineTemplate(CLI::App* app, utils::CallForCommandline::Mode mode) {
        std::stringstream out;

        createCommandLineTemplate(out, app, mode);

        std::string outString = out.str();
        while (app->get_parent() != nullptr) {
            app = app->get_parent();
            std::string parentOptions = createCommandLineOptions(app, mode);
            outString =
                std::string(app->get_name()).append(" ").append(!parentOptions.empty() ? parentOptions.append(" ") : "").append(outString);
        }

        if (outString.empty()) {
            outString = Config::getApplicationName();
        }

        return outString;
    }

    static std::string getCommandLine(CLI::App* commandlineTriggerApp) {
        const std::string modeString = commandlineTriggerApp->get_option("--command-line")->as<std::string>();

        utils::CallForCommandline::Mode mode = utils::CallForCommandline::Mode::STANDARD;
        std::ostringstream out;

        if (modeString == "standard") {
            out << "Below is a command line viewing all non-default and required options:\n"
                   "* Options show their configured value\n"
                   "* Required but not yet configured options show <REQUIRED> as value\n"
                   "* Options marked as <REQUIRED> need to be configured for a successful bootstrap"
                << std::endl;
            mode = utils::CallForCommandline::Mode::STANDARD;

        } else if (modeString == "active") {
            out << "Below is a command line viewing the active set of options with their default or configured values:\n"
                   "* Options show either their configured or default value\n"
                   "* Required but not yet configured options show <REQUIRED> as value\n"
                   "* Options marked as <REQUIRED> need to be configured for a successful bootstrap"
                << std::endl;
            mode = utils::CallForCommandline::Mode::ACTIVE;
        } else if (modeString == "complete") {
            out << "Below is a command line viewing the complete set of options with their default values\n"
                   "* Options show their default value\n"
                   "* Required but not yet configured options show <REQUIRED> as value\n"
                   "* Options marked as <REQUIRED> need to be configured for a successful bootstrap"
                << std::endl;
            mode = utils::CallForCommandline::Mode::COMPLETE;
        } else if (modeString == "required") {
            out << "Below is a command line viewing required options only:\n"
                   "* Options show either their configured or default value\n"
                   "* Required but not yet configured options show <REQUIRED> as value\n"
                   "* Options marked as <REQUIRED> need to be configured for a successful bootstrap"
                << std::endl;
            mode = utils::CallForCommandline::Mode::REQUIRED;
        }

        out << std::endl
            << Color::Code::FG_GREEN << "command@line" << Color::Code::FG_DEFAULT << ":" << Color::Code::FG_BLUE << "~/> "
            << Color::Code::FG_DEFAULT << createCommandLineTemplate(commandlineTriggerApp, mode) << std::endl
            << std::endl;

        return std::move(out).str();
    }

    static std::string getConfig(CLI::App* configTriggeredApp) {
        std::stringstream out;

        try {
            const auto formatter = std::dynamic_pointer_cast<CLI::ConfigFormatter>(configTriggeredApp->get_config_formatter());
            const bool extensive = configTriggeredApp->get_option("--show-config")->as<std::string>() == "extensive";
            out << (formatter != nullptr ? formatter->to_config(configTriggeredApp, true, true, "", extensive)
                                         : configTriggeredApp->config_to_str(true, true));
        } catch (const CLI::ParseError& e) {
            out << std::string{"["} << Color::Code::FG_RED << "Error" << Color::Code::FG_DEFAULT
                << "] Showing current config: " << configTriggeredApp->get_name() << " " << e.get_name() << " " << e.what();
        }

        return std::move(out).str();
    }

    bool Config::writeConfig(const std::string& filename) {
        std::ofstream confFile(filename.empty() ? configRoot.getOption("--write-config")->as<std::string>() : filename);
        if (confFile.is_open()) {
            confFile << configRoot.configToStr();
            confFile.close();
        }

        return static_cast<bool>(confFile);
    }

    static std::string diagnosticColor(Color::Code code) {
        const PreserveErrno preserveErrno;
        return ::isatty(STDERR_FILENO) == 1 ? std::string{} + code : std::string{};
    }

    static void doWriteConfig(utils::SubCommand* subCommand) {
        try {
            if (Config::writeConfig(subCommand->getOption("--write-config")->as<std::string>())) {
                std::cout << std::string{"["} << Color::Code::FG_GREEN << "SUCCESS" << Color::Code::FG_DEFAULT
                          << "] Writing config file: " + subCommand->getOption("--write-config")->as<std::string>() << std::endl
                          << std::endl;
            } else {
                const std::string error = std::strerror(errno);
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << "Error" << diagnosticColor(Color::Code::FG_DEFAULT)
                          << "] Writing config file: " << error << std::endl;
            }
        } catch (const CLI::ParseError& e) {
            std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << "Error" << diagnosticColor(Color::Code::FG_DEFAULT)
                      << "] Writing config file: " << e.get_name() << " " << e.what() << std::endl;
        }
    }

    static std::string getHelp(utils::SubCommand* subCommand, CLI::App* helpTriggerApp) {
        std::stringstream out;

        const std::string helpMode =
            (helpTriggerApp != nullptr ? helpTriggerApp->get_option("--help") : subCommand->getOption("--help"))->as<std::string>();

        const CLI::App* helpApp = nullptr;
        CLI::AppFormatMode mode = CLI::AppFormatMode::Normal;
        if (helpMode == "exact") {
            helpApp = helpTriggerApp;
        } else if (helpMode == "expanded") {
            helpApp = helpTriggerApp;
            mode = CLI::AppFormatMode::All;
        }
        try {
            out << subCommand->help(helpApp, mode);
        } catch (CLI::ParseError& e) {
            out << std::string{"["} << Color::Code::FG_RED << "Error" << Color::Code::FG_DEFAULT << "] Show help: " << e.get_name() << " "
                << e.what();
        }

        return std::move(out).str();
    }

    ConfigRoot::ConfigRoot()
        : utils::SubCommand(nullptr, std::make_shared<utils::AppWithPtr>("Root of config", "", this), "", false) {
        logger::Logger::init();
        logger::Logger::defer();
        logger::LogManager::init();
    }

    ConfigRoot::~ConfigRoot() {
    }

    void ConfigRoot::applySemanticLoggingPolicy() {
        const auto parsedLevel = utils::config::parseLogLevel(std::to_string(logLevelOpt->as<int>()));
        logger::Logger::setLogLevel(parsedLevel.legacyLevel);
        logger::LogManager::setGlobalLevel(parsedLevel.semanticLevel);
        logger::LogManager::setFormat(utils::config::parseLogFormat(logFormatOpt->as<std::string>()));

        const auto configuredValues = [](CLI::Option* option) {
            std::vector<std::string> values;
            if (option->count() > 0) {
                for (const std::string& value : option->as<std::vector<std::string>>()) {
                    if (!value.empty() && value != "false") {
                        values.push_back(value);
                    }
                }
            }
            return values;
        };

        for (const std::string& value : configuredValues(logOriginLevelOpt)) {
            for (const auto& [key, level] : utils::config::parseKeyValueLevelList(value)) {
                logger::LogManager::setOriginLevel(utils::config::parseLogOrigin(key), level);
            }
        }
        for (const std::string& value : configuredValues(logBoundaryLevelOpt)) {
            for (const auto& [key, level] : utils::config::parseKeyValueLevelList(value)) {
                logger::LogManager::setBoundaryLevel(utils::config::parseLogBoundary(key), level);
            }
        }
        for (const std::string& value : configuredValues(logComponentLevelOpt)) {
            for (const auto& [component, level] : utils::config::parseKeyValueLevelList(value)) {
                logger::LogManager::setComponentLevel(component, level);
            }
        }
        for (const std::string& value : configuredValues(logInstanceLevelOpt)) {
            for (const auto& [instance, level] : utils::config::parseKeyValueLevelList(value)) {
                logger::LogManager::setInstanceLevel(instance, level);
            }
        }
    }

    ConfigRoot* ConfigRoot::addRootOptions(const std::string& applicationName,
                                           const std::string& userName,
                                           const std::string& groupName,
                                           const std::string& configDirectory,
                                           const std::string& logDirectory,
                                           const std::string& pidDirectory) {
        this->applicationName = applicationName;
        this->pidDirectory = pidDirectory;

        description("Configuration for Application '" + applicationName + "'");

        footer("Application '" + applicationName +
               "' powered by SNode.C\n"
               "(C) 2020-2026 Volker Christian <me@vchrist.at>\n"
               "https://github.com/SNodeC/snode.c");

        addConfigFlag(configDirectory + "/" + applicationName + ".conf");

        writeConfigOpt = setConfigurable(addOption( //
                                             "-w,--write-config",
                                             "Write config file and exit",
                                             "configfile",
                                             configDirectory + "/" + applicationName + ".conf",
                                             !CLI::ExistingDirectory),
                                         false)
                             ->expected(0, 1);

        killOpt = setConfigurable(addFlag("-k,--kill", "Kill running daemon", "", CLI::Validator()), false);

        logLevelOpt = setConfigurable(
            addOption(
                "--log-level", "Log level (0/off, 1/critical, 2/error, 3/warn, 4/info, 5/debug, 6/trace)", "level", 4, logLevelValidator()),
            true);

        verboseLevelOpt = setConfigurable(
            addOption("--verbose-level", "Legacy verbose level (0..10; no semantic-log effect)", "level", 2, CLI::Range(0, 10)), true);

        logFormatOpt = setConfigurable(addOption("--log-format",
                                                 "Semantic log format",
                                                 "text|json",
                                                 std::string("text"),
                                                 semanticValidator(
                                                     [](std::string_view value) {
                                                         utils::config::parseLogFormat(value);
                                                     },
                                                     "FORMAT")),
                                       true);

        logOriginLevelOpt =
            setConfigurable(addOption("--log-origin-level",
                                      "Semantic origin log level override (framework|application=level)",
                                      "origin=level",
                                      CLI::TypeValidator<std::string>() & semanticValidator(
                                                                              [](std::string_view value) {
                                                                                  for (const auto& [key, level] :
                                                                                       utils::config::parseKeyValueLevelList(value)) {
                                                                                      (void) level;
                                                                                      utils::config::parseLogOrigin(key);
                                                                                  }
                                                                              },
                                                                              "ORIGIN_LEVEL"))
                                ->expected(0, -1),
                            true);

        logBoundaryLevelOpt = setConfigurable(
            addOption("--log-boundary-level",
                      "Semantic boundary log level override (application|configuration|instance|connection|context|system=level)",
                      "boundary=level",
                      CLI::TypeValidator<std::string>() & semanticValidator(
                                                              [](std::string_view value) {
                                                                  for (const auto& [key, level] :
                                                                       utils::config::parseKeyValueLevelList(value)) {
                                                                      (void) level;
                                                                      utils::config::parseLogBoundary(key);
                                                                  }
                                                              },
                                                              "BOUNDARY_LEVEL"))
                ->expected(0, -1),
            true);

        logComponentLevelOpt =
            setConfigurable(addOption("--log-component-level",
                                      "Semantic component log level override (component=level)",
                                      "component=level",
                                      CLI::TypeValidator<std::string>() & semanticValidator(
                                                                              [](std::string_view value) {
                                                                                  utils::config::parseKeyValueLevelList(value);
                                                                              },
                                                                              "COMPONENT_LEVEL"))
                                ->expected(0, -1),
                            true);

        logInstanceLevelOpt =
            setConfigurable(addOption("--log-instance-level",
                                      "Semantic instance log level override (instance=level)",
                                      "instance=level",
                                      CLI::TypeValidator<std::string>() & semanticValidator(
                                                                              [](std::string_view value) {
                                                                                  utils::config::parseKeyValueLevelList(value);
                                                                              },
                                                                              "INSTANCE_LEVEL"))
                                ->expected(0, -1),
                            true);

        logFileOpt = setConfigurable(addLogFileFlag(logDirectory + "/" + applicationName + ".log"), true);

        monochromLogOpt = setConfigurable(addFlagFunction( //
                                              "-m{true},--monochrom{true}",
                                              [&monochromLogOpt = this->monochromLogOpt]() {
                                                  if (monochromLogOpt->as<bool>()) {
                                                      logger::Logger::setDisableColor(true);
                                                  } else {
                                                      logger::Logger::setDisableColor(false);
                                                  }
                                              },
                                              "Monochrom log output",
                                              "BOOL",
                                              logger::Logger::getDisableColor() ? "true" : "false",
                                              CLI::IsMember({"true", "false"})),
                                          true)
                              ->trigger_on_parse();

        setConfigurable(
            addOption("--log-console", "Console log stream", "stream", std::string("stderr"), CLI::IsMember({"stdout", "stderr"})), true);

        quietOpt = setConfigurable(addFlag( //
                                       "-q{true},--quiet{true}",
                                       "Quiet mode",
                                       "BOOL",
                                       "false",
                                       CLI::IsMember({"true", "false"})),
                                   true);

        enforceLogFileOpt = setConfigurable(addFlag( //
                                                "-e{true},--enforce-log-file{true}",
                                                "Enforce writing of logs to file for foreground applications",
                                                "BOOL",
                                                "false",
                                                CLI::IsMember({"true", "false"})),
                                            true);

        daemonizeOpt = setConfigurable(addFlag( //
                                           "-d{true},--daemonize{true}",
                                           "Start application as daemon",
                                           "BOOL",
                                           "false",
                                           CLI::IsMember({"true", "false"})),
                                       true);

        userNameOpt = setConfigurable(addOption( //
                                          "-u,--user-name",
                                          "Run daemon under specific user permissions",
                                          "username",
                                          userName,
                                          CLI::TypeValidator<std::string>()),
                                      true);

        groupNameOpt = setConfigurable(addOption( //
                                           "-g,--group-name",
                                           "Run daemon under specific group permissions",
                                           "groupname",
                                           groupName,
                                           CLI::TypeValidator<std::string>()),
                                       true);

        aliasOpt = setConfigurable(addOption("-a,--aliases",
                                             "Make an instance also known as an alias in configuration files",
                                             "instance=instance_alias [instance=instance_alias [...]]",
                                             CLI::TypeValidator<std::string>()),
                                   false);

        versionOpt = addVersionFlag("1.0-rc1");

        return this;
    }

    bool ConfigRoot::isConfigOnly() const {
        return helpTriggerApp != nullptr || showConfigTriggerApp != nullptr || commandlineTriggerApp != nullptr ||
               (versionOpt != nullptr && versionOpt->count() != 0) || (writeConfigOpt != nullptr && writeConfigOpt->count() != 0);
    }

    bool ConfigRoot::parse1(int argc, char* argv[]) {
        allowExtras(true);

        helpOpt->get_validator()->active(false);

        bool proceed = parse2(argc, argv, ParsePhase::Initial);

        helpOpt->get_validator()->active(true);

        if (proceed) {
            if (killOpt->count() > 0) {
                try {
                    const pid_t daemonPid =
                        utils::Daemon::stopDaemon(pidDirectory + "/" + std::string(std::filesystem::path(argv[0]).filename()) + ".pid");
                    std::cout << "Daemon terminated: Pid = " << daemonPid << std::endl;
                } catch (const DaemonError& e) {
                    std::cerr << "DaemonError: " << e.what() << std::endl;
                } catch (const DaemonFailure& e) {
                    std::cerr << "DaemonFailure: " << e.what() << std::endl;
                }

                proceed = false;
            } else {
                if (!isConfigOnly()) {
                    applySemanticLoggingPolicy();
                    logger::Logger::setVerboseLevel(verboseLevelOpt->as<int>());
                }

                logger::Logger::setConsoleStderr(getOption("--log-console")->as<std::string>() == "stderr");
                if (monochromLogOpt->count() > 0) {
                    logger::Logger::setDisableColor(monochromLogOpt->as<bool>());
                }
                logger::Logger::setQuiet(quietOpt->as<bool>());

                allowExtras(false);
            }
        }

        return proceed;
    }

    void ConfigRoot::terminate() {
        // A runtime parse can change --daemonize, but cannot change how this process started.
        std::ifstream pidFile(pidDirectory + "/" + applicationName + ".pid");
        pid_t pid = 0;
        if (pidFile >> pid && getpid() == pid) {
            Daemon::erasePidFile(pidDirectory + "/" + applicationName + ".pid");
        } else if (isatty(STDIN_FILENO)) {
            const int flags = fcntl(STDIN_FILENO, F_GETFL);
            if (flags >= 0 && fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) >= 0) {
                char buf[1024];
                while (read(STDIN_FILENO, buf, 1024) > 0) {
                }
                static_cast<void>(fcntl(STDIN_FILENO, F_SETFL, flags));
            }
        }

        removeSubCommand();
    }

    bool ConfigRoot::parse2(int argc, char* argv[], ParsePhase phase) {
        bool proceed = false;

        try {
            try {
                try {
                    aliases.clear();

                    helpTriggerApp = nullptr;
                    showConfigTriggerApp = nullptr;
                    commandlineTriggerApp = nullptr;

                    parse(argc, argv);

                    // Process startup belongs to this invocation, never to a retained parser callback.
                    if (phase == ParsePhase::Bootstrap) {
                        if (helpTriggerApp == nullptr && showConfigTriggerApp == nullptr && commandlineTriggerApp == nullptr &&
                            writeConfigOpt->count() == 0) {
                            applySemanticLoggingPolicy();
                            logger::Logger::setVerboseLevel(verboseLevelOpt->as<int>());
                            logger::LogManager::freeze();
                        }

                        if (daemonizeOpt->as<bool>() && helpTriggerApp == nullptr && showConfigTriggerApp == nullptr &&
                            writeConfigOpt->count() == 0 && commandlineTriggerApp == nullptr) {
                            std::cerr << "Running as daemon (double fork)" << std::endl;
                            utils::Daemon::startDaemon(pidDirectory + "/" + applicationName + ".pid",
                                                       userNameOpt->as<std::string>(),
                                                       groupNameOpt->as<std::string>());
                            logger::Logger::setQuiet();
                            const std::string logFile = logFileOpt->as<std::string>();
                            if (!logFile.empty()) {
                                logger::Logger::logToFile(logFile);
                            }
                        } else if (enforceLogFileOpt->as<bool>()) {
                            const std::string logFile = logFileOpt->as<std::string>();
                            if (!logFile.empty()) {
                                if (!quietOpt->as<bool>()) {
                                    std::cerr << "Writing logs to file " << logFile << std::endl;
                                }
                                logger::Logger::logToFile(logFile);
                            }
                        }
                    }

                    if (phase != ParsePhase::Initial) {
                        if (showConfigTriggerApp != nullptr) {
                            std::cout << getConfig(showConfigTriggerApp);
                        } else if (commandlineTriggerApp != nullptr) {
                            std::cout << getCommandLine(commandlineTriggerApp);
                        } else if (getOption("--write-config")->count() > 0) {
                            doWriteConfig(this);
                        } else {
                            proceed = true;
                        }
                    } else {
                        proceed = true;
                    }
                } catch (const CLI::Success&) {
                    if (phase != ParsePhase::Initial) {
                        throw;
                    }

                    proceed = true;
                } catch (const CLI::ParseError& e) {
                    if (helpTriggerApp != nullptr || showConfigTriggerApp != nullptr || commandlineTriggerApp != nullptr ||
                        versionOpt->count() > 0) {
                        std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                                  << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << e.what() << std::endl
                                  << std::endl;

                        if (versionOpt->count() > 0) {
                            throw CLI::CallForVersion();
                        }
                        if (helpTriggerApp != nullptr) {
                            throw CLI::CallForHelp();
                        }
                        if (showConfigTriggerApp != nullptr) {
                            std::cout << getConfig(showConfigTriggerApp);
                        } else if (commandlineTriggerApp != nullptr) {
                            std::cout << getCommandLine(commandlineTriggerApp);
                        }
                    } else {
                        if (phase != ParsePhase::Runtime) {
                            logger::Logger::setQuiet();
                        }
                        throw;
                    }
                }
            } catch (const DaemonError& e) {
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << "Error" << diagnosticColor(Color::Code::FG_DEFAULT)
                          << "] Daemonize: " << e.what() << " ... exiting" << std::endl;
            } catch (const DaemonFailure& e) {
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << "Failure"
                          << diagnosticColor(Color::Code::FG_DEFAULT) << "] Daemonize: " << e.what() << " ... exiting" << std::endl;
            } catch (const DaemonSignaled& e) {
                std::cerr << "Pid: " << getpid() << ", child pid: " << e.getPid() << ": " << e.what() << std::endl;
            } catch (const CLI::CallForHelp&) {
                std::cout << getHelp(this, helpTriggerApp);
            } catch (const CLI::CallForVersion&) {
                std::cout << version() << std::endl << std::endl;
            } catch (const CLI::ConversionError& e) {
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                          << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << e.what() << std::endl;
                throw;
            } catch (const CLI::ArgumentMismatch& e) {
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                          << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << e.what() << std::endl;
                throw;
            } catch (const CLI::ConfigError& e) {
                std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                          << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << e.what() << std::endl;
                std::cerr << "              Adding '-w' on the command line may solve this problem" << std::endl;
                throw;
            } catch (const CLI::ParseError& e) {
                const std::string what = e.what();
                if (what.find("[Option Group: ") != std::string::npos) { // If CLI11 throws that error it means for us there are
                                                                         // unconfigured anonymous instances
                    std::cerr << diagnosticColor(Color::Code::FG_RED) << e.get_name() << diagnosticColor(Color::Code::FG_DEFAULT)
                              << " Anonymous instance(s) not configured in source code " << std::endl;
                } else {
                    std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                              << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << what << std::endl;
                }
                throw;
            }
        } catch ([[maybe_unused]] const CLI::ParseError& e) {
            std::cerr << std::endl << "Append -h or --help to your command line for more information." << std::endl;
        } catch (const CLI::Error& e) {
            std::cerr << std::string{"["} << diagnosticColor(Color::Code::FG_RED) << e.get_name()
                      << diagnosticColor(Color::Code::FG_DEFAULT) << "] " << e.what() << std::endl;

            std::cerr << std::endl << "Append -h or --help to your command line for more information." << std::endl;
        }

        return proceed;
    }

    bool Config::init(int argc, char* argv[]) {
        bool proceed = true;

        Config::argc = argc;
        Config::argv = argv;

        applicationName = std::filesystem::path(argv[0]).filename();

        uid_t euid = 0;
        const struct passwd* pw = nullptr;
        const struct group* gr = nullptr;

        if ((pw = getpwuid(getuid())) == nullptr) {
            proceed = false;
        } else if ((gr = getgrgid(pw->pw_gid)) == nullptr) {
            proceed = false;
        } else if ((euid = geteuid()) == 0) {
            configDirectory = "/etc/snode.c";
            logDirectory = "/var/log/snode.c";
            pidDirectory = "/var/run/snode.c";
        } else {
            const char* homedir = std::getenv("HOME");
            if (homedir == nullptr || *homedir != '/') {
                homedir = pw->pw_dir;
            }

            const char* xdgConfigHome = std::getenv("XDG_CONFIG_HOME");
            configDirectory = xdgConfigHome != nullptr && *xdgConfigHome == '/' ? xdgConfigHome
                              : homedir != nullptr && *homedir == '/'           ? std::string(homedir) + "/.config"
                                                                                : "";

            const char* xdgStateHome = std::getenv("XDG_STATE_HOME");
            logDirectory = xdgStateHome != nullptr && *xdgStateHome == '/' ? xdgStateHome
                           : homedir != nullptr && *homedir == '/'         ? std::string(homedir) + "/.local/state"
                                                                           : "";

            const char* xdgRuntimeHome = std::getenv("XDG_RUNTIME_DIR");
            pidDirectory = xdgRuntimeHome != nullptr && *xdgRuntimeHome == '/' ? xdgRuntimeHome
                           : homedir != nullptr && *homedir == '/'             ? std::string(homedir) + "/.local/run"
                                                                               : "";
            if (!configDirectory.empty() && !logDirectory.empty() && !pidDirectory.empty()) {
                configDirectory += "/snode.c";
                logDirectory += "/snode.c";
                pidDirectory += "/snode.c";
            } else {
                proceed = false;
            }
        }

        if (proceed) {
            if (std::filesystem::create_directories(configDirectory)) {
                std::filesystem::permissions(
                    configDirectory,
                    (std::filesystem::perms::owner_all | std::filesystem::perms::group_read | std::filesystem::perms::group_exec) &
                        ~std::filesystem::perms::others_all);
                if (geteuid() == 0) {
                    const struct group* gr = nullptr;
                    if ((gr = getgrnam(XSTR(GROUP_NAME))) != nullptr) {
                        if (chown(configDirectory.c_str(), euid, gr->gr_gid) < 0) {
                            const std::string error = std::strerror(errno);
                            std::cerr << "Warning: Can not set group ownership of '" << configDirectory << "' to 'snodec':" << error
                                      << std::endl;
                        }
                    } else {
                        std::cerr << "Error: Can not find group 'snodec'. Add it using groupadd or addgroup" << std::endl;
                        std::cerr << "       and add the current user to this group." << std::endl;
                        std::filesystem::remove(configDirectory);
                        proceed = false;
                    }
                }
            }
        }

        if (proceed) {
            if (std::filesystem::create_directories(logDirectory)) {
                std::filesystem::permissions(logDirectory,
                                             (std::filesystem::perms::owner_all | std::filesystem::perms::group_all) &
                                                 ~std::filesystem::perms::others_all);
                if (geteuid() == 0) {
                    const struct group* gr = nullptr;
                    if ((gr = getgrnam(XSTR(GROUP_NAME))) != nullptr) {
                        if (chown(logDirectory.c_str(), euid, gr->gr_gid) < 0) {
                            const std::string error = std::strerror(errno);
                            std::cerr << "Warning: Can not set group ownership of '" << logDirectory << "' to 'snodec':" << error
                                      << std::endl;
                        }
                    } else {
                        std::cerr << "Error: Can not find group 'snodec'. Add it using groupadd or addgroup" << std::endl;
                        std::cerr << "       and add the current user to this group." << std::endl;
                        std::filesystem::remove(logDirectory);
                        proceed = false;
                    }
                }
            }
        }

        if (proceed) {
            if (std::filesystem::create_directories(pidDirectory)) {
                std::filesystem::permissions(pidDirectory,
                                             geteuid() == 0 ? std::filesystem::perms::owner_all | std::filesystem::perms::group_all
                                                            : std::filesystem::perms::owner_all);
                if (geteuid() == 0) {
                    const struct group* gr = nullptr;
                    if ((gr = getgrnam(XSTR(GROUP_NAME))) != nullptr) {
                        if (chown(pidDirectory.c_str(), euid, gr->gr_gid) < 0) {
                            const std::string error = std::strerror(errno);
                            std::cerr << "Warning: Can not set group ownership of '" << pidDirectory << "' to 'snodec':" << error
                                      << std::endl;
                        }
                    } else {
                        std::cerr << "Error: Can not find group 'snodec'. Add it using groupadd or addgroup." << std::endl;
                        std::cerr << "       and add the current user to this group." << std::endl;
                        std::filesystem::remove(pidDirectory);
                        proceed = false;
                    }
                }
            }
        }

        if (proceed) {
            configRoot.addRootOptions(applicationName, pw->pw_name, gr->gr_name, configDirectory, logDirectory, pidDirectory);

            proceed = configRoot.parse1(argc, argv);
        }

        return proceed;
    }

    bool Config::bootstrap() {
        return configRoot.parse2(argc, argv, ConfigRoot::ParsePhase::Bootstrap);
    }

    bool Config::reconfigure() {
        return configRoot.parse2(argc, argv, ConfigRoot::ParsePhase::Runtime);
    }

    void Config::parse() {
        configRoot.parse(argc, argv);
    }

    void Config::terminate() {
        configRoot.terminate();
    }

    const std::string& Config::getApplicationName() {
        return applicationName;
    }

    int Config::getLogLevel() {
        return configRoot.logLevelOpt->as<int>();
    }

    int Config::getVerboseLevel() {
        return configRoot.verboseLevelOpt->as<int>();
    }

    int Config::argc = 0;
    char** Config::argv = nullptr;

    ConfigRoot Config::configRoot;

    std::string Config::applicationName;

    std::string Config::configDirectory;
    std::string Config::logDirectory;
    std::string Config::pidDirectory;

} // namespace utils
