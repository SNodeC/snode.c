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

#include "web/http/server/Response.h"

#include "SocketContext.h"
#include "core/EventReceiver.h"
#include "core/State.h"
#include "core/file/FileReader.h"
#include "core/socket/stream/SocketConnection.h"
#include "web/http/MimeTypes.h"
#include "web/http/StatusCodes.h"
#include "web/http/server/SemanticLog.h"
#include "web/http/server/SocketContextUpgradeFactorySelector.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/SemanticLogger.h"
#include "utils/system/time.h"
#include "web/http/CiStringMap.h"
#include "web/http/http_utils.h"

#include <cerrno>
#include <filesystem>
#include <numeric>
#include <sstream>
#include <system_error>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

#define to_hex_str(int_val) (static_cast<std::ostringstream const&>(std::ostringstream() << std::uppercase << std::hex << int_val)).str()

namespace web::http::server {

    Response::Response(SocketContext* socketContext)
        : socketContext(socketContext) {
    }

    Response::~Response() {
        disconnect();
    }

    void Response::disconnect() {
        if (isConnected() && Sink::isStreaming()) {
            socketContext->streamEof();
        }

        stop();
        fileNotificationOwner.reset();
        socketContext = nullptr;
    }

    bool Response::isConnected() const {
        return socketContext != nullptr;
    }

    void Response::init() {
        fileNotificationOwner.reset();
        statusCode = 200;
        httpMajor = 1;
        httpMinor = 1;
        headers.clear();
        cookies.clear();
        trailer.clear();
        contentLength = 0;
        contentSent = 0;
        sourceFailed = false;
        sourceConnectAccepted = false;
        headerSent = false;
        connectionState = ConnectionState::Default;
        transferEncoding = TransferEncoding::HTTP10;
    }

    Response& Response::status(int statusCode) {
        this->statusCode = statusCode;

        return *this;
    }

    Response& Response::append(const std::string& field, const std::string& value) {
        const std::map<std::string, std::string>::iterator it = headers.find(field);

        if (it != headers.end()) {
            set(field, it->second.append(", ").append(value));
        } else {
            set(field, value);
        }

        return *this;
    }

    Response& Response::set(const std::map<std::string, std::string>& headers, bool overwrite) {
        for (const auto& [field, value] : headers) {
            set(field, value, overwrite);
        }

        return *this;
    }

    Response& Response::set(const std::string& field, const std::string& value, bool overwrite) {
        if (!value.empty()) {
            if (overwrite) {
                headers.insert_or_assign(field, value);
            } else {
                headers.insert({field, value});
            }

            if (web::http::ciEquals(field, "Connection")) {
                if (web::http::ciContains(headers[field], "keep-alive")) {
                    connectionState = ConnectionState::Keep;
                } else if (web::http::ciContains(headers[field], "close")) {
                    connectionState = ConnectionState::Close;
                }
            } else if (web::http::ciEquals(field, "Content-Length")) {
                contentLength = std::stoul(value);
                transferEncoding = TransferEncoding::Identity;
                headers.erase("Transfer-Encoding");
            } else if (web::http::ciEquals(field, "Transfer-Encoding")) {
                if (web::http::ciContains(headers[field], "chunked")) {
                    transferEncoding = TransferEncoding::Chunked;
                    headers.erase("Content-Length");
                }
                if (web::http::ciContains(headers[field], "compressed")) {
                }
                if (web::http::ciContains(headers[field], "deflate")) {
                }
                if (web::http::ciContains(headers[field], "gzip")) {
                }
            } else if (web::http::ciEquals(field, "Content-Encoding")) {
                if (web::http::ciContains(headers[field], "compressed")) {
                }
                if (web::http::ciContains(headers[field], "deflate")) {
                }
                if (web::http::ciContains(headers[field], "gzip")) {
                }
                if (web::http::ciContains(headers[field], "br")) {
                }
            }
        } else {
            headers.erase(field);
        }

        return *this;
    }

    Response& Response::type(const std::string& type) {
        return set("Content-Type", type);
    }

    Response& Response::cookie(const std::string& name, const std::string& value, const std::map<std::string, std::string>& options) {
        cookies.insert({name, CookieOptions(value, options)});

        return *this;
    }

    Response& Response::clearCookie(const std::string& name, const std::map<std::string, std::string>& options) {
        std::map<std::string, std::string> opts = options;

        opts.erase("Max-Age");
        const time_t time = 0;
        opts["Expires"] = httputils::to_http_date(utils::system::gmtime(&time));

        return cookie(name, "", opts);
    }

    Response& Response::setTrailer(const std::string& field, const std::string& value, bool overwrite) {
        if (!value.empty()) {
            if (overwrite) {
                trailer.insert_or_assign(field, value);
            } else {
                trailer.insert({field, value});
            }
            if (!headers.contains("Trailer")) {
                set("Trailer", field);
            } else {
                headers["Trailer"].append("," + field);
            }
        } else {
            trailer.erase(field);
        }

        return *this;
    }

    void Response::send(const char* chunk, std::size_t chunkLen) {
        if (isConnected() && headerSent) {
            if (chunkLen > 0) {
                sendFragment(chunk, chunkLen);
            }
            onSourceEof();
        } else if (isConnected()) {
            if (chunkLen > 0) {
                set("Content-Type", "application/octet-stream", false);
            }
            set("Content-Length", std::to_string(chunkLen));

            sendHeader();
            sendFragment(chunk, chunkLen);
            sendCompleted();
        }
    }

    void Response::send(const std::string& chunk) {
        if (!chunk.empty()) {
            set("Content-Type", "text/html; charset=utf-8", false);
        }

        send(chunk.data(), chunk.size());
    }

    void Response::sendStatus(int statusCode) {
        status(statusCode);

        send(StatusCode::reason(statusCode));
    }

    /* Just an UML-Sequence diagram test */
    /** Sequence diagram of res.upgrade(req).
@startuml
!include web/http/server/pu/response_upgrade.pu
@enduml
     */
    void Response::upgrade(const std::shared_ptr<Request>& request, const std::function<void(const std::string&)>& status) {
        if (isConnected()) {
            auto log = semantic::httpServerLog(*socketContext->getSocketConnection());

            auto* connection = socketContext->getSocketConnection();
            core::socket::stream::SocketContext* nextContext = nullptr;
            std::string socketContextUpgradeName;

            if (request != nullptr) {
                if (log.enabled(logger::LogLevel::Debug)) {
                    const std::string prefix = "Initiating upgrade: " + request->method + " " + request->url + " HTTP/" +
                                               std::to_string(httpMajor) + "." + std::to_string(httpMinor) + "\n";
                    const auto formatted = httputils::toStringPresentation(request->method,
                                                                           request->url,
                                                                           "HTTP/" + std::to_string(request->httpMajor) + "." +
                                                                               std::to_string(request->httpMinor),
                                                                           request->queries,
                                                                           request->headers,
                                                                           {},
                                                                           request->cookies,
                                                                           std::vector<char>());
                    log.emit(logger::LogLevel::Debug,
                             logger::PresentedMessage{.plain = prefix + formatted.plain, .terminal = prefix + formatted.terminal});
                }
                if (web::http::ciContains(request->get("connection"), "Upgrade")) {
                    SocketContextUpgradeFactory* socketContextUpgradeFactory =
                        SocketContextUpgradeFactorySelector::instance()->select(*request, *this);

                    if (socketContextUpgradeFactory != nullptr) {
                        const auto name = socketContextUpgradeFactory->name();
                        log.debug() << "SocketContextUpgradeFactory create success for: " << name;

                        nextContext = socketContextUpgradeFactory->create(connection);

                        if (nextContext != nullptr) {
                            socketContextUpgradeName = name;
                            log.debug() << "SocketContextUpgrade create success for: " << socketContextUpgradeName;

                            if (log.enabled(logger::LogLevel::Debug)) {
                                const std::string prefix = "Response to upgrade request: " + request->method + " " + request->url +
                                                           " HTTP/" + std::to_string(request->httpMajor) + "." +
                                                           std::to_string(request->httpMinor) + "\n";
                                const auto formatted =
                                    httputils::toStringPresentation("HTTP/" + std::to_string(httpMajor) + "." + std::to_string(httpMinor),
                                                                    std::to_string(statusCode),
                                                                    StatusCode::reason(statusCode),
                                                                    headers,
                                                                    cookies,
                                                                    {});
                                log.emit(
                                    logger::LogLevel::Debug,
                                    logger::PresentedMessage{.plain = prefix + formatted.plain, .terminal = prefix + formatted.terminal});
                            }
                        } else {
                            log.debug() << "SocketContextUpgrade create failed for: " << name;

                            set("Connection", "close").status(404);
                        }
                    } else {
                        log.debug() << "SocketContextUpgradeFactory create failed for all of: " << request->get("upgrade");

                        set("Connection", "close").status(404);
                    }
                } else {
                    log.debug() << "No upgrade requested";

                    set("Connection", "close").status(400);
                }
            } else {
                log.error() << "Upgrade request has gone away";

                set("Connection", "close").status(500);
            }
            log.debug() << "Upgrade bootstrap " << (!socketContextUpgradeName.empty() ? "success" : "failed");
            log.debug() << "      Protocol selected: " << socketContextUpgradeName;
            log.debug() << "  Subprotocol  selected: " << header("Sec-WebSocket-Protocol");
            if (request) {
                log.debug() << "      Protocol requested: " << request->get("upgrade");
                log.debug() << "   Subprotocol requested: " << request->get("Sec-WebSocket-Protocol");
            }
            if (nextContext != nullptr) {
                this->status(101).end();
            } else {
                sendStatus(statusCode);
            }
            connection->setSocketContext(nextContext, [status, protocol = std::move(socketContextUpgradeName)] {
                status(protocol);
            });
        } else {
            semantic::httpServerLog().error() << "Unexpected disconnect during upgrade";
        }
    }

    void Response::sendFile(const std::string& file, const std::function<void(int)>& onStatus) {
        if (isConnected()) {
            std::error_code ec;
            const auto path = std::filesystem::canonical(file, ec);
            int error = ENOENT;
            std::unique_ptr<core::file::FileReader> reader;
            if (!ec) {
                if (std::filesystem::is_regular_file(path, ec)) {
                    reader.reset(core::file::FileReader::open(path.string()));
                    error = errno;
                } else {
                    error = EEXIST;
                }
            }
            if (core::eventLoopState() != core::State::STOPPING) {
                if (!fileNotificationOwner) {
                    fileNotificationOwner = std::make_shared<bool>(true);
                }
                core::EventReceiver::atNextTick([owner = std::weak_ptr(fileNotificationOwner), onStatus, error] {
                    if (!owner.expired() && core::eventLoopState() != core::State::STOPPING) {
                        onStatus(error);
                    }
                });
            }
            if (reader != nullptr) {
                status(200);
                set("Content-Type", web::http::MimeTypes::contentType(path.string()), false);
                set("Last-Modified", httputils::file_mod_http_date(path.string()), false);
                if (httpMajor == 1) {
                    if (httpMinor == 1) {
                        set("Transfer-Encoding", "chunked");
                    } else {
                        set("Content-Length", std::to_string(std::filesystem::file_size(path)));
                    }
                }
                auto* source = reader.release();
                if (!pipe(source)) {
                    source->stop();
                }
            } else {
                status(404);
            }
        }
    }

    bool Response::pipe(core::pipe::Source* source) {
        sourceConnectAccepted = false;

        return source != nullptr && isConnected() && !Sink::isStreaming() && source->pipe(this) && sourceConnectAccepted;
    }

    void Response::end() {
        send("");
    }

    Response& Response::sendHeader() {
        if (isConnected() && !headerSent) {
            headerSent = true;
            socketContext->responseStarted(*this);

            socketContext->sendToPeer("HTTP/" + std::to_string(httpMajor)
                                                    .append(".")
                                                    .append(std::to_string(httpMinor))
                                                    .append(" ")
                                                    .append(std::to_string(statusCode))
                                                    .append(" ")
                                                    .append(StatusCode::reason(statusCode))
                                                    .append("\r\n"));
            socketContext->sendToPeer("Date: " + httputils::to_http_date() + "\r\n");

            set("X-Powered-By", "SNode.C");

            for (const auto& [field, value] : headers) {
                socketContext->sendToPeer(std::string(field).append(": ").append(value).append("\r\n"));
            }

            for (const auto& [cookie, cookieValue] : cookies) {
                const std::string cookieString = std::accumulate(
                    cookieValue.getOptions().begin(),
                    cookieValue.getOptions().end(),
                    cookie + "=" + cookieValue.getValue(),
                    [](const std::string& str, const std::pair<const std::string&, const std::string&> option) -> std::string {
                        return str + "; " + option.first + (!option.second.empty() ? "=" + option.second : "");
                    });
                socketContext->sendToPeer("Set-Cookie: " + cookieString + "\r\n");
            }

            socketContext->sendToPeer("\r\n");
        }

        return *this;
    }

    Response& Response::sendFragment(const char* chunk, std::size_t chunkLen) {
        // RFC 9110 / Express semantics: HEAD responses must not include a message body.
        if (requestMethod != "HEAD" && isConnected()) {
            if (transferEncoding == TransferEncoding::Chunked) {
                socketContext->sendToPeer(to_hex_str(chunkLen).append("\r\n"));
            }

            socketContext->sendToPeer(chunk, chunkLen);
            contentSent += chunkLen;

            if (transferEncoding == TransferEncoding::Chunked || web::http::ciContains(headers["Content-Type"], "text/event-stream")) {
                socketContext->sendToPeer("\r\n");
                contentLength += chunkLen;
            }
        }

        return *this;
    }

    Response& Response::sendFragment(const std::string& chunk) {
        return sendFragment(chunk.data(), chunk.size());
    }

    void Response::sendCompleted(bool boundedStream) {
        if (isConnected()) {
            if (requestMethod != "HEAD" && !sourceFailed && transferEncoding == TransferEncoding::Chunked) {
                if (boundedStream) {
                    std::string completion = "0\r\n";

                    if (!trailer.empty()) {
                        for (const auto& [field, value] : trailer) {
                            completion.append(field).append(": ").append(value).append("\r\n");
                        }
                    }

                    completion.append("\r\n");

                    socketContext->sendToPeer(completion);
                } else {
                    sendFragment(""); // For transfer encoding chunked. Terminate the chunk sequence.

                    if (!trailer.empty()) {
                        for (auto& [field, value] : trailer) {
                            socketContext->sendToPeer(std::string(field).append(":").append(value).append("\r\n"));
                        }

                        socketContext->sendToPeer("\r\n");
                    }
                }
            }

            const bool isHead = (requestMethod == "HEAD");
            if (isHead) {
                // Pretend we sent the full body length; this prevents keep-alive logic from treating HEAD as incomplete.
                contentSent = contentLength;
            }
            socketContext->responseCompleted(
                *this, !sourceFailed && (isHead || contentSent == contentLength || (httpMajor == 1 && httpMinor == 0)));
        }
    }

    void Response::onSourceConnect(core::pipe::Source* source) {
        if (isConnected()) {
            if (socketContext->streamToPeer(source)) {
                if (requestMethod != "HEAD" && httpMajor == 1 && httpMinor == 1 && !headers.contains("Content-Length") &&
                    !headers.contains("Transfer-Encoding")) {
                    set("Transfer-Encoding", "chunked");
                }

                sendHeader();
                sourceConnectAccepted = true;
                source->start();
            } else {
                stop();
            }
        } else {
            stop();
        }
    }

    void Response::onSourceData(const char* chunk, std::size_t chunkLen) {
        if (requestMethod != "HEAD" && transferEncoding == TransferEncoding::Identity &&
            (contentSent > contentLength || chunkLen > contentLength - contentSent)) {
            onSourceError(EMSGSIZE);
        } else if (isConnected()) {
            sendFragment(chunk, chunkLen);
        } else {
            onSourceError(EPIPE);
        }
    }

    void Response::onSourceEof() {
        if (isConnected()) {
            socketContext->streamEof();
        }

        stop();
        sendCompleted(true);
    }

    void Response::onSourceError(int errnum) {
        errno = errnum;
        sourceFailed = true;

        if (isConnected()) {
            socketContext->streamEof();
        }

        stop();

        if (isConnected()) {
            socketContext->close();
        }

        sendCompleted();
    }

    const std::string& Response::header(const std::string& field) {
        return headers[field];
    }

    SocketContext* Response::getSocketContext() const {
        return socketContext;
    }

} // namespace web::http::server
