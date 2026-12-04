/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef DOXYGEN_SHOULD_SKIP_THIS

// IWYU pragma: no_include <spdlog/async_logger-inl.h>
// IWYU pragma: no_include <spdlog/details/file_helper-inl.h>
// IWYU pragma: no_include <spdlog/details/log_msg-inl.h>
// IWYU pragma: no_include <spdlog/details/os-inl.h>
// IWYU pragma: no_include <spdlog/details/thread_pool-inl.h>
// IWYU pragma: no_include <spdlog/fmt/fmt.h>
// IWYU pragma: no_include <spdlog/sinks/ansicolor_sink-inl.h>
// IWYU pragma: no_include <spdlog/sinks/base_sink-inl.h>
// IWYU pragma: no_include <spdlog/sinks/rotating_file_sink-inl.h>

#include "log/detail/SpdlogBackend.h"

#include "utils/hexdump.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <spdlog/async_logger.h>
#include <spdlog/common.h>
#include <spdlog/details/log_msg.h>
#include <spdlog/details/thread_pool.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/ansicolor_sink.h>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <stdio.h>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {
    class SignalBlockGuard {
    public:
        SignalBlockGuard() {
            sigset_t blockedSignals{};
            if (::sigfillset(&blockedSignals) != 0) {
                throw std::system_error(errno, std::generic_category(), "sigfillset");
            }

            const int error = ::pthread_sigmask(SIG_BLOCK, &blockedSignals, &previousMask);
            if (error != 0) {
                throw std::system_error(error, std::generic_category(), "pthread_sigmask");
            }
        }

        ~SignalBlockGuard() {
            static_cast<void>(::pthread_sigmask(SIG_SETMASK, &previousMask, nullptr));
        }

        SignalBlockGuard(const SignalBlockGuard&) = delete;
        SignalBlockGuard& operator=(const SignalBlockGuard&) = delete;

    private:
        sigset_t previousMask{};
    };

    enum class RenderMode : std::uint8_t { Plain, Color, Json };

    enum PayloadFlag : std::uint16_t {
        HasInstance = 1U << 0U,
        HasRole = 1U << 1U,
        HasConnection = 1U << 2U,
        HasEvent = 1U << 3U,
        HasTerminalMessage = 1U << 4U,
        HasError = 1U << 5U,
        HasSource = 1U << 6U,
        HasHexDump = 1U << 7U
    };

    std::optional<spdlog::level::level_enum> mapSemanticLevel(const ::logger::LogLevel level) {
        switch (level) {
            case ::logger::LogLevel::Trace:
                return spdlog::level::trace;
            case ::logger::LogLevel::Debug:
                return spdlog::level::debug;
            case ::logger::LogLevel::Info:
                return spdlog::level::info;
            case ::logger::LogLevel::Warn:
                return spdlog::level::warn;
            case ::logger::LogLevel::Error:
                return spdlog::level::err;
            case ::logger::LogLevel::Critical:
                return spdlog::level::critical;
            case ::logger::LogLevel::Off:
                return std::nullopt;
        }
        return std::nullopt;
    }

    template <typename Value>
    void appendValue(std::string& target, const Value value) {
        static_assert(std::is_trivially_copyable_v<Value>);
        target.append(reinterpret_cast<const char*>(&value), sizeof(value));
    }

    template <typename Value>
    bool takeValue(std::string_view& source, Value& value) {
        static_assert(std::is_trivially_copyable_v<Value>);
        if (source.size() < sizeof(value)) {
            return false;
        }
        std::memcpy(&value, source.data(), sizeof(value));
        source.remove_prefix(sizeof(value));
        return true;
    }

    void appendString(std::string& target, const std::string_view value) {
        appendValue(target, static_cast<std::uint64_t>(value.size()));
        target.append(value);
    }

    bool takeString(std::string_view& source, std::string& value) {
        std::uint64_t encodedSize = 0;
        if (!takeValue(source, encodedSize)) {
            return false;
        }
        const auto size = static_cast<std::size_t>(encodedSize);
        if (static_cast<std::uint64_t>(size) != encodedSize || source.size() < size) {
            return false;
        }
        value.assign(source.data(), size);
        source.remove_prefix(size);
        return true;
    }
} // namespace

namespace logger::detail {

    class SpdlogBackend::Impl {
    public:
        void init() {
            semanticWorkerLogger.reset();
            semanticConsoleLogger.reset();
            semanticFileLogger.reset();
            threadPool.reset();
            semanticConsoleSink = std::make_shared<spdlog::sinks::stderr_color_sink_st>();
            semanticConsoleLogger = makeLogger("snodec-semantic-console", semanticConsoleSink);
            semanticFileSink.reset();
            pending.clear();
            deferred = false;
            asyncStarted = false;
            discard = false;
            quietMode = false;
            disableColor = ::isatty(::fileno(stderr)) == 0;
            configuredVerboseLevel = 0;
            configuredLogLevel = 0;
        }

        void defer() {
            deferred = true;
        }

        void startAsync() {
            if (asyncStarted || discard) {
                return;
            }

            constexpr std::size_t queueSize = 8192;
            {
                const SignalBlockGuard signalBlockGuard;
                threadPool = std::make_shared<spdlog::details::thread_pool>(queueSize, 1);
            }

            for (const LogRecord& record : pending) {
                emitSemantic(record, semanticConsoleLogger, semanticFileLogger);
            }
            pending.clear();

            deferred = false;
            asyncStarted = true;
            updateWorkerLogger();
        }

        void shutdown() {
            asyncStarted = false;
            semanticWorkerLogger.reset();
            threadPool.reset();

            if (semanticConsoleSink) {
                semanticConsoleSink->flush();
            }
            if (semanticFileSink) {
                semanticFileSink->flush();
            }
        }

        void discardPending() {
            pending.clear();
            discard = true;
        }

        void setQuiet(const bool quiet) {
            quietMode = quiet;
            updateWorkerLogger();
        }

        void setConsoleStderr(const bool consoleStderr) {
            if (consoleStderr) {
                semanticConsoleSink = std::make_shared<spdlog::sinks::stderr_color_sink_st>();
            } else {
                semanticConsoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_st>();
            }
            semanticConsoleLogger = makeLogger("snodec-semantic-console", semanticConsoleSink);
            disableColor = ::isatty(::fileno(consoleStderr ? stderr : stdout)) == 0;
            updateWorkerLogger();
        }

        void setDisableColor(const bool disableColorValue) {
            disableColor = disableColorValue;
        }

        bool getDisableColor() const {
            return disableColor;
        }

        void setTickResolver(Logger::TickResolver resolver) {
            tickResolver = std::move(resolver);
        }

        void setLogLevel(const int level) {
            configuredLogLevel = level;
        }

        void setVerboseLevel(const int level) {
            configuredVerboseLevel = std::max(0, level);
        }

        void setLogFile(const std::string& logFile) {
            constexpr std::size_t maxSize = 2 * 1024 * 1024;
            constexpr std::size_t maxFiles = 3;
            semanticFileSink = std::make_shared<spdlog::sinks::rotating_file_sink_st>(logFile, maxSize, maxFiles);
            semanticFileLogger = makeLogger("snodec-semantic-file", semanticFileSink);
            updateWorkerLogger();
        }

        void disableLogFile() {
            semanticFileLogger.reset();
            semanticFileSink.reset();
            updateWorkerLogger();
        }

        bool shouldLog(const Level level) const {
            if (level == Level::VERBOSE) {
                return true;
            }
            switch (configuredLogLevel) {
                case 6:
                    return true;
                case 5:
                    return level != Level::TRACE;
                case 4:
                    return level == Level::INFO || level == Level::WARNING || level == Level::ERROR || level == Level::FATAL;
                case 3:
                    return level == Level::WARNING || level == Level::ERROR || level == Level::FATAL;
                case 2:
                    return level == Level::ERROR || level == Level::FATAL;
                case 1:
                    return level == Level::FATAL;
                default:
                    return false;
            }
        }

        bool shouldVerbose(const int verboseLevel) const {
            return verboseLevel >= 0 && verboseLevel <= configuredVerboseLevel;
        }

        bool semanticStdoutUsesColor() const {
            return !quietMode && semanticConsoleSink && !disableColor;
        }

        void emitSemantic(const LogRecord& record) {
            if (discard) {
                return;
            }
            if (deferred) {
                pending.push_back(record);
                return;
            }
            if (asyncStarted) {
                const auto spdlogLevel = mapSemanticLevel(record.level);
                if (spdlogLevel && semanticWorkerLogger) {
                    semanticWorkerLogger->log(*spdlogLevel, encodeRecord(record));
                }
                return;
            }
            emitSemantic(record, semanticConsoleLogger, semanticFileLogger);
        }

    private:
        template <typename Sink>
        static std::shared_ptr<spdlog::logger> makeLogger(const std::string& name, const std::shared_ptr<Sink>& sink) {
            auto logger = std::make_shared<spdlog::logger>(name, sink);
            logger->set_level(spdlog::level::trace);
            logger->set_pattern("%v");
            return logger;
        }

        template <typename Sink>
        std::shared_ptr<spdlog::logger> makeAsyncLogger(const std::string& name, const std::shared_ptr<Sink>& sink) {
            auto logger = std::make_shared<spdlog::async_logger>(name, sink, threadPool, spdlog::async_overflow_policy::block);
            logger->set_level(spdlog::level::trace);
            logger->set_pattern("%v");
            return logger;
        }

        struct DecodedRecord {
            LogRecord record;
            RenderMode mode;
        };

        struct RenderedRecord {
            spdlog::level::level_enum level;
            std::string plain;
            std::string terminal;
        };

        std::string encodeRecord(const LogRecord& record) const {
            const RenderMode mode = LogManager::format() == LogManager::Format::Json ? RenderMode::Json
                                    : disableColor                                   ? RenderMode::Plain
                                                                                     : RenderMode::Color;
            std::uint16_t flags = 0;
            std::array<std::string_view, 10> strings{record.component, record.message};
            std::size_t stringCount = 2;
            if (record.instance) {
                flags |= HasInstance;
                strings[stringCount++] = *record.instance;
            }
            if (record.role) {
                flags |= HasRole;
            }
            if (record.connection) {
                flags |= HasConnection;
                strings[stringCount++] = *record.connection;
            }
            if (record.event) {
                flags |= HasEvent;
                strings[stringCount++] = *record.event;
            }
            if (record.terminalMessage) {
                flags |= HasTerminalMessage;
                strings[stringCount++] = *record.terminalMessage;
            }
            if (record.error) {
                flags |= HasError;
                strings[stringCount++] = record.error->text;
            }
            if (record.source) {
                flags |= HasSource;
                strings[stringCount++] = record.source->file;
                strings[stringCount++] = record.source->func;
            }
            if (record.hexDump) {
                flags |= HasHexDump;
                strings[stringCount++] = *record.hexDump;
            }

            const auto header = std::tuple{
                std::uint8_t{1},
                static_cast<std::int64_t>(record.v),
                static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(record.ts.time_since_epoch()).count()),
                static_cast<std::uint8_t>(record.level),
                static_cast<std::uint8_t>(record.origin),
                static_cast<std::uint8_t>(record.boundary),
                static_cast<std::uint8_t>(record.messageFormat),
                static_cast<std::uint8_t>(mode),
                flags,
                static_cast<std::uint8_t>(record.role.value_or(LogRole::Unknown)),
                static_cast<std::int64_t>(record.error ? record.error->code : 0),
                static_cast<std::int64_t>(record.source ? record.source->line : 0)};
            std::size_t payloadSize = std::apply(
                                          [](const auto&... values) {
                                              return (sizeof(values) + ...);
                                          },
                                          header) +
                                      sizeof(std::uint64_t);
            for (std::size_t index = 0; index < stringCount; ++index) {
                payloadSize += sizeof(std::uint64_t) + strings[index].size();
            }
            for (const std::string& argument : record.messageArguments) {
                payloadSize += sizeof(std::uint64_t) + argument.size();
            }
            std::string payload;
            payload.reserve(payloadSize);
            std::apply(
                [&payload](const auto&... values) {
                    (appendValue(payload, values), ...);
                },
                header);
            for (std::size_t index = 0; index < stringCount; ++index) {
                appendString(payload, strings[index]);
            }
            appendValue(payload, static_cast<std::uint64_t>(record.messageArguments.size()));
            for (const std::string& argument : record.messageArguments) {
                appendString(payload, argument);
            }
            return payload;
        }

        static std::optional<DecodedRecord> decodeRecord(const spdlog::details::log_msg& message) {
            std::string_view payload(message.payload.data(), message.payload.size());
            std::uint8_t payloadVersion = 0;
            std::int64_t recordVersion = 0;
            std::int64_t timestamp = 0;
            std::uint8_t level = 0;
            std::uint8_t origin = 0;
            std::uint8_t boundary = 0;
            std::uint8_t messageFormat = 0;
            std::uint8_t mode = 0;
            std::uint16_t flags = 0;
            std::uint8_t role = 0;
            std::int64_t errorCode = 0;
            std::int64_t sourceLine = 0;
            if (!takeValue(payload, payloadVersion) || !takeValue(payload, recordVersion) || !takeValue(payload, timestamp) ||
                !takeValue(payload, level) || !takeValue(payload, origin) || !takeValue(payload, boundary) ||
                !takeValue(payload, messageFormat) || !takeValue(payload, mode) || !takeValue(payload, flags) ||
                !takeValue(payload, role) || !takeValue(payload, errorCode) || !takeValue(payload, sourceLine) || payloadVersion != 1 ||
                recordVersion < std::numeric_limits<int>::min() || recordVersion > std::numeric_limits<int>::max() ||
                level > static_cast<std::uint8_t>(LogLevel::Off) || origin > static_cast<std::uint8_t>(LogOrigin::Application) ||
                boundary > static_cast<std::uint8_t>(LogBoundary::System) ||
                messageFormat > static_cast<std::uint8_t>(LogMessageFormat::Strict) || mode > static_cast<std::uint8_t>(RenderMode::Json) ||
                role > static_cast<std::uint8_t>(LogRole::Client) || errorCode < std::numeric_limits<int>::min() ||
                errorCode > std::numeric_limits<int>::max() || sourceLine < std::numeric_limits<int>::min() ||
                sourceLine > std::numeric_limits<int>::max()) {
                return std::nullopt;
            }

            DecodedRecord decoded;
            LogRecord& record = decoded.record;
            record.v = static_cast<int>(recordVersion);
            record.ts = std::chrono::system_clock::time_point(std::chrono::nanoseconds(timestamp));
            record.level = static_cast<LogLevel>(level);
            record.origin = static_cast<LogOrigin>(origin);
            record.boundary = static_cast<LogBoundary>(boundary);
            record.messageFormat = static_cast<LogMessageFormat>(messageFormat);
            decoded.mode = static_cast<RenderMode>(mode);
            if (!takeString(payload, record.component) || !takeString(payload, record.message))
                return std::nullopt;
            if ((flags & HasInstance) != 0) {
                record.instance.emplace();
                if (!takeString(payload, *record.instance))
                    return std::nullopt;
            }
            if ((flags & HasRole) != 0)
                record.role = static_cast<LogRole>(role);
            if ((flags & HasConnection) != 0) {
                record.connection.emplace();
                if (!takeString(payload, *record.connection))
                    return std::nullopt;
            }
            if ((flags & HasEvent) != 0) {
                record.event.emplace();
                if (!takeString(payload, *record.event))
                    return std::nullopt;
            }
            if ((flags & HasTerminalMessage) != 0) {
                record.terminalMessage.emplace();
                if (!takeString(payload, *record.terminalMessage))
                    return std::nullopt;
            }
            if ((flags & HasError) != 0) {
                record.error = LogError{static_cast<int>(errorCode), {}};
                if (!takeString(payload, record.error->text))
                    return std::nullopt;
            }
            if ((flags & HasSource) != 0) {
                record.source = LogSource{{}, static_cast<int>(sourceLine), {}};
                if (!takeString(payload, record.source->file) || !takeString(payload, record.source->func))
                    return std::nullopt;
            }
            if ((flags & HasHexDump) != 0) {
                record.hexDump.emplace();
                if (!takeString(payload, *record.hexDump))
                    return std::nullopt;
            }
            std::uint64_t argumentCount = 0;
            if (!takeValue(payload, argumentCount) || argumentCount > payload.size() / sizeof(std::uint64_t))
                return std::nullopt;
            record.messageArguments.reserve(static_cast<std::size_t>(argumentCount));
            for (std::uint64_t argument = 0; argument < argumentCount; ++argument) {
                record.messageArguments.emplace_back();
                if (!takeString(payload, record.messageArguments.back()))
                    return std::nullopt;
            }
            if (!payload.empty())
                return std::nullopt;
            return decoded;
        }

        static std::optional<RenderedRecord> renderRecord(LogRecord record, const RenderMode mode) {
            const auto spdlogLevel = mapSemanticLevel(record.level);
            if (!spdlogLevel)
                return std::nullopt;
            if (record.messageFormat != LogMessageFormat::None) {
                record.message = formatMessage(record.message, record.messageArguments, record.messageFormat);
                record.messageArguments.clear();
                record.messageFormat = LogMessageFormat::None;
            }
            if (record.hexDump) {
                const std::string heading = record.message;
                record.message += '\n';
                record.message += utils::hexDump(*record.hexDump);
                if (mode == RenderMode::Color) {
                    record.terminalMessage =
                        heading + '\n' +
                        utils::hexDump(record.hexDump->data(), record.hexDump->size(), 0, false, utils::terminalHexDumpPalette);
                }
            }
            const bool json = mode == RenderMode::Json;
            return RenderedRecord{*spdlogLevel,
                                  json ? formatJsonV1(record) : formatText(record),
                                  mode == RenderMode::Color ? formatText(record, true) : std::string()};
        }

        void updateWorkerLogger() {
            const auto consoleSink = quietMode ? nullptr : semanticConsoleSink;
            if (!asyncStarted || (!consoleSink && !semanticFileSink)) {
                semanticWorkerLogger.reset();
                return;
            }
            auto callbackSink = std::make_shared<spdlog::sinks::callback_sink_st>(
                [consoleSink, fileSink = semanticFileSink](const spdlog::details::log_msg& message) {
                    auto decoded = decodeRecord(message);
                    if (decoded) {
                        const auto rendered = renderRecord(std::move(decoded->record), decoded->mode);
                        if (rendered) {
                            if (consoleSink) {
                                consoleSink->log({message.time,
                                                  message.source,
                                                  message.logger_name,
                                                  message.level,
                                                  rendered->terminal.empty() ? rendered->plain : rendered->terminal});
                            }
                            if (fileSink) {
                                fileSink->log({message.time, message.source, message.logger_name, message.level, rendered->plain});
                            }
                        }
                    }
                });
            semanticWorkerLogger = makeAsyncLogger("snodec-semantic-worker", callbackSink);
        }

        void emitSemantic(const LogRecord& record,
                          const std::shared_ptr<spdlog::logger>& consoleLogger,
                          const std::shared_ptr<spdlog::logger>& fileLogger) const {
            const RenderMode mode = LogManager::format() == LogManager::Format::Json ? RenderMode::Json
                                    : disableColor                                   ? RenderMode::Plain
                                                                                     : RenderMode::Color;
            const auto rendered = renderRecord(record, mode);
            if (!rendered)
                return;
            if (!quietMode && consoleLogger)
                consoleLogger->log(rendered->level, rendered->terminal.empty() ? rendered->plain : rendered->terminal);
            if (fileLogger)
                fileLogger->log(rendered->level, rendered->plain);
        }

        std::shared_ptr<spdlog::details::thread_pool> threadPool;
        std::shared_ptr<spdlog::sinks::sink> semanticConsoleSink;
        std::shared_ptr<spdlog::sinks::rotating_file_sink_st> semanticFileSink;
        std::shared_ptr<spdlog::logger> semanticConsoleLogger;
        std::shared_ptr<spdlog::logger> semanticFileLogger;
        std::shared_ptr<spdlog::logger> semanticWorkerLogger;
        std::vector<LogRecord> pending;

        Logger::TickResolver tickResolver;
        int configuredLogLevel = 0;
        int configuredVerboseLevel = 0;
        bool deferred = false;
        bool asyncStarted = false;
        bool discard = false;
        bool quietMode = false;
        bool disableColor = false;
    };

    SpdlogBackend::SpdlogBackend()
        : impl_(std::make_unique<Impl>()) {
    }

    SpdlogBackend::~SpdlogBackend() = default;

    void SpdlogBackend::init() {
        impl_->init();
    }

    void SpdlogBackend::defer() {
        impl_->defer();
    }

    void SpdlogBackend::startAsync() {
        impl_->startAsync();
    }

    void SpdlogBackend::shutdown() {
        impl_->shutdown();
    }

    void SpdlogBackend::discardPending() {
        impl_->discardPending();
    }

    void SpdlogBackend::setQuiet(const bool quiet) {
        impl_->setQuiet(quiet);
    }

    void SpdlogBackend::setConsoleStderr(const bool consoleStderr) {
        impl_->setConsoleStderr(consoleStderr);
    }

    void SpdlogBackend::setDisableColor(const bool disableColor) {
        impl_->setDisableColor(disableColor);
    }

    bool SpdlogBackend::getDisableColor() const {
        return impl_->getDisableColor();
    }

    void SpdlogBackend::setTickResolver(Logger::TickResolver resolver) {
        impl_->setTickResolver(std::move(resolver));
    }

    void SpdlogBackend::setLogFile(const std::string& logFile) {
        impl_->setLogFile(logFile);
    }

    void SpdlogBackend::disableLogFile() {
        impl_->disableLogFile();
    }

    void SpdlogBackend::emitSemantic(const LogRecord& record) {
        impl_->emitSemantic(record);
    }

    bool SpdlogBackend::semanticStdoutUsesColor() const {
        return impl_->semanticStdoutUsesColor();
    }

    bool SpdlogBackend::shouldLog(const Level level) const {
        return impl_->shouldLog(level);
    }

    bool SpdlogBackend::shouldVerbose(const int verboseLevel) const {
        return impl_->shouldVerbose(verboseLevel);
    }

    void SpdlogBackend::setLogLevel(const int level) {
        impl_->setLogLevel(level);
    }

    void SpdlogBackend::setVerboseLevel(const int level) {
        impl_->setVerboseLevel(level);
    }

} // namespace logger::detail
