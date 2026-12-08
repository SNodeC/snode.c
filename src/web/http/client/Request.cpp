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

#include "web/http/client/Request.h"

#include "core/file/FileReader.h"
#include "core/socket/stream/SocketConnection.h"
#include "web/http/MimeTypes.h"
#include "web/http/TransferEncoding.h"
#include "web/http/client/SemanticLog.h"
#include "web/http/client/SocketContext.h"
#include "web/http/client/SocketContextUpgradeFactorySelector.h"
#include "web/http/decoder/Chunked.h"
#include "web/http/decoder/HTTP10Response.h"
#include "web/http/decoder/Identity.h"

//

#include "commands/EndCommand.h"
#include "commands/SendFileCommand.h"
#include "commands/SendFragmentCommand.h"
#include "commands/SendHeaderCommand.h"
#include "commands/UpgradeCommand.h"
#include "core/EventReceiver.h"
#include "core/State.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "log/SemanticLogger.h"
#include "web/http/http_utils.h"

#include <cerrno>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

#define to_hex_str(int_val) (static_cast<std::ostringstream const&>(std::ostringstream() << std::uppercase << std::hex << int_val)).str()

namespace web::http::client {

    Request::Request(const std::string& connectionName, const std::string& hostFieldValue)
        : hostFieldValue(hostFieldValue)
        , connectionName(connectionName) {
        host(hostFieldValue);
        set("X-Powered-By", "SNode.C");
    }

    Request::Request(Request&& request) noexcept
        : hostFieldValue(request.hostFieldValue) // NOLINT
        , method(std::move(request.method))
        , url(std::move(request.url))
        , httpMajor(request.httpMajor)
        , httpMinor(request.httpMinor)
        , count(request.count)
        , queries(std::move(request.queries))
        , headers(std::move(request.headers))
        , cookies(std::move(request.cookies))
        , trailer(std::move(request.trailer))
        , connectionName(request.connectionName)
        , contentLength(request.contentLength)
        , transferEncoding(request.transferEncoding)
        , connectionState(request.connectionState) {
        request.count++;

        host(hostFieldValue);
        set("X-Powered-By", "SNode.C");
    }

    std::string Request::getConnectionName() const {
        return connectionName;
    }

    void MasterRequest::setMasterRequest(const std::shared_ptr<MasterRequest>& masterRequest) {
        this->masterRequest = masterRequest;
    }

    std::shared_ptr<MasterRequest> MasterRequest::getMasterRequest() const {
        return masterRequest.lock();
    }

    SocketContext* MasterRequest::getSocketContext() const {
        return socketContext;
    }

    bool MasterRequest::isConnected() const {
        return socketContext != nullptr;
    }

    Request& Request::host(const std::string& hostFieldValue) {
        set("Host", hostFieldValue, true);

        return *this;
    }

    Request& Request::append(const std::string& field, const std::string& value) {
        const std::map<std::string, std::string>::iterator it = headers.find(field);

        if (it != headers.end()) {
            set(field, it->second.append(", ").append(value));
        } else {
            set(field, value);
        }

        return *this;
    }

    Request& Request::set(const std::string& field, const std::string& value, bool overwrite) {
        if (!value.empty()) {
            if (overwrite) {
                headers.insert_or_assign(field, value);
            } else {
                headers.insert({field, value});
            }

            if (web::http::ciEquals(field, "Connection")) {
                if (web::http::ciContains(headers[field], "close")) {
                    connectionState = ConnectionState::Close;
                } else if (web::http::ciContains(headers[field], "keep-alive")) {
                    connectionState = ConnectionState::Keep;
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

    Request& Request::set(const std::map<std::string, std::string>& headers, bool overwrite) {
        for (const auto& [field, value] : headers) {
            set(field, value, overwrite);
        }

        return *this;
    }

    Request& Request::type(const std::string& type) {
        headers.insert({"Content-Type", type});

        return *this;
    }

    Request& Request::cookie(const std::string& name, const std::string& value) {
        cookies.insert({name, value});

        return *this;
    }

    Request& Request::cookie(const std::map<std::string, std::string>& cookies) {
        for (const auto& [name, value] : cookies) {
            cookie(name, value);
        }

        return *this;
    }

    Request& Request::query(const std::string& key, const std::string& value) {
        queries.insert({key, value});

        return *this;
    }

    Request& Request::setTrailer(const std::string& field, const std::string& value, bool overwrite) {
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

    std::string Request::header(const std::string& field) const {
        auto fieldElement = headers.find(field);

        return fieldElement != headers.end() ? fieldElement->second : "";
    }

    const std::map<std::string, std::string>& Request::getQueries() const {
        return queries;
    }

    const CiStringMap<std::string>& Request::getHeaders() const {
        return headers;
    }

    const CiStringMap<std::string>& Request::getTrailer() const {
        return trailer;
    }

    const CiStringMap<std::string>& Request::getCookies() const {
        return cookies;
    }

    MasterRequest::MasterRequest(SocketContext* socketContext, const std::string& host)
        : Request(socketContext->getSocketConnection()->getConnectionName(), host)
        , socketContext(socketContext) {
        this->init();
    }

    MasterRequest::MasterRequest(MasterRequest&& request) noexcept
        : Request(std::move(request))
        , requestCommands(std::move(request.requestCommands))
        , contentLengthSent(request.contentLengthSent)
        , deliveryFailed(request.deliveryFailed)
        , streamResponse(request.streamResponse)
        , onResponseReceived(std::move(request.onResponseReceived))
        , onResponseParseError(std::move(request.onResponseParseError))
        , socketContext(request.socketContext)
        , masterRequest(request.masterRequest) { // NOLINT
        request.init();
    }

    MasterRequest::~MasterRequest() {
        for (const RequestCommand* requestCommand : requestCommands) {
            delete requestCommand;
        }

        if (isConnected() && Sink::isStreaming()) {
            socketContext->streamEof();
        }
    }

    void MasterRequest::init() {
        method = "GET";
        url = "/";
        httpMajor = 1;
        httpMinor = 1;
        queries.clear();
        headers.clear();
        cookies.clear();
        trailer.clear();
        requestCommands.clear();
        transferEncoding = TransferEncoding::HTTP10;
        contentLength = 0;
        contentLengthSent = 0;
        deliveryFailed = false;
        streamResponse = false;
        connectionState = ConnectionState::Default;
    }

    void MasterRequest::disconnect() {
        if (isConnected() && Sink::isStreaming()) {
            socketContext->streamEof();
        }

        stop();
        socketContext = nullptr;
    }

    bool
    MasterRequest::send(const char* chunk,
                        std::size_t chunkLen,
                        const std::function<void(const std::shared_ptr<Request>&, const std::shared_ptr<Response>&)>& onResponseReceived,
                        const std::function<void(const std::shared_ptr<Request>&, const std::string&)>& onResponseParseError) {
        bool queued = true;

        if (isConnected()) {
            const std::shared_ptr<MasterRequest> newRequest = std::make_shared<MasterRequest>(std::move(*this));

            if (chunkLen > 0) {
                newRequest->set("Content-Type", "application/octet-stream", false);
            }

            newRequest->sendHeader();
            newRequest->sendFragment(chunk, chunkLen);

            newRequest->requestCommands.push_back(new commands::EndCommand(onResponseReceived, onResponseParseError));

            newRequest->requestPrepared(newRequest);

        } else {
            queued = false;
        }

        return queued;
    }

    bool
    MasterRequest::send(const std::string& chunk,
                        const std::function<void(const std::shared_ptr<Request>&, const std::shared_ptr<Response>&)>& onResponseReceived,
                        const std::function<void(const std::shared_ptr<Request>&, const std::string&)>& onResponseParseError) {
        if (!chunk.empty()) {
            set("Content-Type", "text/html; charset=utf-8", false);
        }

        return send(chunk.data(), chunk.size(), onResponseReceived, onResponseParseError);
    }

    bool MasterRequest::upgrade(
        const std::string& url,
        const std::string& protocols,
        const std::function<void(bool)>& onUpgradeInitiate,
        const std::function<void(const std::shared_ptr<Request>&, const std::shared_ptr<Response>&, bool)>& onResponseReceived,
        const std::function<void(const std::shared_ptr<Request>&, const std::string&)>& onResponseParseError) {
        if (isConnected()) {
            masterRequest.lock()->url = url;

            masterRequest.lock()->requestCommands.push_back(new commands::UpgradeCommand(
                url,
                protocols,
                onUpgradeInitiate,
                [masterRequest = this->masterRequest, onResponseReceived](const std::shared_ptr<Request>& request,
                                                                          const std::shared_ptr<Response>& response) {
                    if (!masterRequest.expired() && masterRequest.lock()->isConnected()) {
                        auto log = semantic::httpClientLog(*masterRequest.lock()->getSocketContext()->getSocketConnection());
                        if (log.enabled(logger::LogLevel::Debug)) {
                            const std::string prefix = "Response to upgrade request: " + request->method + " " + request->url + " HTTP/" +
                                                       std::to_string(request->httpMajor) + "." + std::to_string(request->httpMinor) + "\n";
                            const auto formatted = httputils::toStringPresentation(response->httpVersion,
                                                                                   response->statusCode,
                                                                                   response->reason,
                                                                                   response->headers,
                                                                                   response->cookies,
                                                                                   response->body);
                            log.emit(logger::LogLevel::Debug,
                                     logger::PresentedMessage{.plain = prefix + formatted.plain, .terminal = prefix + formatted.terminal});
                        }

                        std::string socketContextUpgradeName;

                        if (web::http::ciContains(response->get("connection"), "Upgrade")) {
                            SocketContextUpgradeFactory* socketContextUpgradeFactory =
                                SocketContextUpgradeFactorySelector::instance()->select(*request, *response);

                            if (socketContextUpgradeFactory != nullptr) {
                                socketContextUpgradeName = socketContextUpgradeFactory->name();

                                log.debug() << "SocketContextUpgradeFactory create success for: " << socketContextUpgradeName;

                                core::socket::stream::SocketContext* socketContextUpgrade =
                                    socketContextUpgradeFactory->create(masterRequest.lock()->getSocketContext()->getSocketConnection());

                                if (socketContextUpgrade != nullptr) {
                                    log.debug() << "SocketContextUpgrade create success for: " << socketContextUpgradeName;
                                    masterRequest.lock()->getSocketContext()->getSocketConnection()->setSocketContext(socketContextUpgrade);
                                } else {
                                    log.debug() << "SocketContextUpgrade create failed for: " << socketContextUpgradeName;

                                    masterRequest.lock()->getSocketContext()->close();
                                }
                            } else {
                                log.debug() << "SocketContextUpgradeFactory not supported by server: " << request->header("upgrade");

                                masterRequest.lock()->getSocketContext()->close();
                            }
                        } else {
                            log.debug() << "No upgrade requested";

                            masterRequest.lock()->getSocketContext()->close();
                        }

                        log.debug() << "upgrade bootstrap " << (!socketContextUpgradeName.empty() ? "success" : "failed");
                        log.debug() << "      Protocol selected: " << socketContextUpgradeName;
                        log.debug() << "              requested: " << request->header("upgrade");
                        log.debug() << "  Subprotocol  selected: " << response->get("Sec-WebSocket-Protocol");
                        log.debug() << "              requested: " << request->header("Sec-WebSocket-Protocol");

                        onResponseReceived(request, response, !socketContextUpgradeName.empty());
                    }
                },
                onResponseParseError));

            const std::shared_ptr<MasterRequest> newRequest = std::make_shared<MasterRequest>(std::move(*this));

            requestPrepared(newRequest);
        }

        return isConnected();
    }

    bool MasterRequest::stream(const std::string& body,
                               const std::function<void(const std::shared_ptr<Response>&)>& onHeaders,
                               const std::function<void(std::string_view)>& onData,
                               const std::function<void()>& onComplete,
                               const std::function<void(const std::string&)>& onError) {
        streamResponse = true;
        const std::weak_ptr<MasterRequest> owner = masterRequest;
        const bool queued = send(
            body,
            [owner, onHeaders, onData, onComplete, onError](const std::shared_ptr<Request>&, const std::shared_ptr<Response>& response) {
                onHeaders(response);
                if (const auto request = owner.lock(); request && request->isConnected()) {
                    auto* context = request->getSocketContext();
                    if (web::http::ciContains(response->headers["Content-Type"], "text/event-stream")) {
                        std::shared_ptr<web::http::ContentDecoder> decoder;
                        const bool identity = !web::http::ciContains(response->headers["Transfer-Encoding"], "chunked") &&
                                              response->headers.contains("Content-Length");
                        if (web::http::ciContains(response->headers["Transfer-Encoding"], "chunked")) {
                            decoder = std::make_shared<web::http::decoder::Chunked>(context);
                        } else if (identity) {
                            decoder =
                                std::make_shared<web::http::decoder::Identity>(context, std::stoull(response->headers["Content-Length"]));
                        } else {
                            decoder = std::make_shared<web::http::decoder::HTTP10Response>(context, 8 * 1024 * 1024);
                        }
                        context->setSseEventReceiver([owner, decoder, identity, onData, onComplete, onError]() {
                            const std::size_t consumed = decoder->read();
                            if (!identity || decoder->isComplete()) {
                                const auto data = decoder->getContent();
                                if (!data.empty()) {
                                    onData(std::string_view(data.data(), data.size()));
                                }
                            }
                            if (const auto active = owner.lock(); active && active->isConnected()) {
                                if (decoder->isError()) {
                                    onError("Invalid or oversized HTTP stream body");
                                    active->getSocketContext()->close();
                                } else if (decoder->isComplete()) {
                                    onComplete();
                                    active->getSocketContext()->close();
                                }
                            }
                            return consumed;
                        });
                    } else {
                        onData(std::string_view(response->body.data(), response->body.size()));
                        onComplete();
                    }
                }
            },
            [onError](const std::shared_ptr<Request>&, const std::string& error) {
                onError(error);
            });
        return queued;
    }

    bool MasterRequest::sendFile(
        const std::string& file,
        const std::function<void(int)>& onStatus,
        const std::function<void(const std::shared_ptr<Request>&, const std::shared_ptr<Response>&)>& onResponseReceived,
        const std::function<void(const std::shared_ptr<Request>&, const std::string&)>& onResponseParseError) {
        bool queued = false;

        if (isConnected()) {
            const std::shared_ptr<MasterRequest> newRequest = std::make_shared<MasterRequest>(std::move(*this));

            newRequest->requestCommands.push_back(new commands::SendFileCommand(file, onStatus, onResponseReceived, onResponseParseError));

            requestPrepared(newRequest);

            queued = true;
        }

        return queued;
    }

    MasterRequest& MasterRequest::sendHeader() {
        if (isConnected()) {
            requestCommands.push_back(new commands::SendHeaderCommand());
        }

        return *this;
    }

    MasterRequest& MasterRequest::sendFragment(const char* chunk, std::size_t chunkLen) {
        if (isConnected()) {
            contentLength += chunkLen;

            requestCommands.push_back(new commands::SendFragmentCommand(chunk, chunkLen));
        }

        return *this;
    }

    MasterRequest& MasterRequest::sendFragment(const std::string& data) {
        return sendFragment(data.data(), data.size());
    }

    bool
    MasterRequest::end(const std::function<void(const std::shared_ptr<Request>&, const std::shared_ptr<Response>&)>& onResponseReceived,
                       const std::function<void(const std::shared_ptr<Request>&, const std::string&)>& onResponseParseError) {
        bool queued = true;

        if (isConnected()) {
            const std::shared_ptr<MasterRequest> newRequest = std::make_shared<MasterRequest>(std::move(*this));

            newRequest->sendHeader();

            newRequest->requestCommands.push_back(new commands::EndCommand(onResponseReceived, onResponseParseError));

            requestPrepared(newRequest);
        } else {
            queued = false;
        }

        return queued;
    }

    bool MasterRequest::initiate(const std::shared_ptr<MasterRequest>& request) {
        bool error = false;
        bool atomar = true;

        for (RequestCommand* requestCommand : requestCommands) {
            if (!error) {
                this->onResponseParseError = requestCommand->onResponseParseError;
                this->onResponseReceived = requestCommand->onResponseReceived;

                atomar = requestCommand->execute(request);
                error = requestCommand->getError();
            }

            delete requestCommand;
        }
        requestCommands.clear();

        if (atomar && !error) {
            requestDelivered();
        }

        return !error;
    }

    bool MasterRequest::executeSendFile(const std::string& file, const std::function<void(int)>& onStatus, bool& error) {
        std::error_code ec;
        const auto path = std::filesystem::canonical(file, ec);
        int status = ENOENT;
        std::unique_ptr<core::file::FileReader> reader;
        if (!ec) {
            if (std::filesystem::is_regular_file(path, ec)) {
                reader.reset(core::file::FileReader::open(path.string()));
                status = errno;
            } else {
                status = EINVAL;
            }
        }
        error = status != 0;
        if (core::eventLoopState() != core::State::STOPPING) {
            core::EventReceiver::atNextTick([owner = masterRequest, onStatus, status] {
                if (const auto request = owner.lock();
                    request && request->isConnected() && core::eventLoopState() != core::State::STOPPING) {
                    onStatus(status);
                }
            });
        }
        const bool atomar = !reader || httpMajor != 1;
        if (reader) {
            if (!atomar) {
                set("Content-Type", web::http::MimeTypes::contentType(path.string()), false);
                set("Last-Modified", httputils::file_mod_http_date(path.string()), false);
                if (httpMinor == 1 && contentLength == 0) {
                    set("Transfer-Encoding", "chunked");
                } else {
                    set("Content-Length", std::to_string(std::filesystem::file_size(path) + contentLength));
                }
            }
            if (reader->pipe(this)) {
                reader.release();
            }
        }
        return atomar;
    }

    bool MasterRequest::executeUpgrade(const std::string& url, const std::string& protocols, const std::function<void(bool)>& onStatus) {
        this->url = url;

        set("Connection", "Upgrade", true);
        set("Upgrade", protocols, true);

        web::http::client::SocketContextUpgradeFactory* socketContextUpgradeFactory =
            web::http::client::SocketContextUpgradeFactorySelector::instance()->select(protocols, *this);
        auto log = semantic::httpClientLog(*socketContext->getSocketConnection());

        if (socketContextUpgradeFactory != nullptr) {
            log.debug() << "SocketContextUpgradeFactory create success: " << socketContextUpgradeFactory->name();
            log.debug() << "Initiating upgrade: " << method << " " << url
                        << " HTTP/" + std::to_string(httpMajor) + "." + std::to_string(httpMinor);

        } else {
            log.debug() << "SocketContextUpgradeFactory create failed: " << protocols;
            log.debug() << "Not initiating upgrade " << method << " " << url
                        << " HTTP/" + std::to_string(httpMajor) + "." + std::to_string(httpMinor);
        }

        if (log.enabled(logger::LogLevel::Debug)) {
            const std::string prefix = "Upgrade request:\n";
            const auto formatted = httputils::toStringPresentation(method,
                                                                   url,
                                                                   "HTTP/" + std::to_string(httpMajor) + "." + std::to_string(httpMinor),
                                                                   queries,
                                                                   headers,
                                                                   trailer,
                                                                   cookies,
                                                                   std::vector<char>());
            log.emit(logger::LogLevel::Debug,
                     logger::PresentedMessage{.plain = prefix + formatted.plain, .terminal = prefix + formatted.terminal});
        }

        if (core::eventLoopState() != core::State::STOPPING) {
            core::EventReceiver::atNextTick([owner = masterRequest, onStatus, selected = socketContextUpgradeFactory != nullptr] {
                if (const auto request = owner.lock();
                    request && request->isConnected() && core::eventLoopState() != core::State::STOPPING) {
                    onStatus(selected);
                }
            });
        }

        if (socketContextUpgradeFactory != nullptr) {
            executeSendHeader();

            socketContextUpgradeFactory->checkRefCount();
        } else {
            socketContext->close();
        }

        return true;
    }

    bool MasterRequest::executeEnd() {
        return true;
    }

    bool MasterRequest::executeSendHeader() {
        if (!deliveryFailed && isConnected()) {
            socketContext->sendToPeer(serializeHeader());
        } else {
            errno = EPIPE;
            deliveryFailed = true;
        }

        return true;
    }

    std::string MasterRequest::serializeHeader() {
        const std::string httpVersion = "HTTP/" + std::to_string(httpMajor) + "." + std::to_string(httpMinor);

        std::string queryString;
        if (!queries.empty()) {
            queryString += "?";
            for (auto& [key, value] : queries) {
                queryString += httputils::url_encode(key) + "=" + httputils::url_encode(value) + "&";
            }
            queryString.pop_back();
        }

        if (!headers.contains("Transfer-Encoding") && contentLength > 0) {
            set("Content-Length", std::to_string(contentLength));
        }

        std::string requestHeader = method + " " + url + queryString + " " + httpVersion + "\r\n";
        requestHeader.append("Date: ").append(httputils::to_http_date()).append("\r\n");

        for (const auto& [field, value] : headers) {
            requestHeader.append(field).append(":").append(value).append("\r\n");
        }

        for (const auto& [name, value] : cookies) {
            requestHeader.append("Cookie:").append(name).append("=").append(value).append("\r\n");
        }

        requestHeader.append("\r\n");

        return requestHeader;
    }

    bool MasterRequest::executeSendFragment(const char* chunk, std::size_t chunkLen) {
        if (!deliveryFailed && isConnected()) {
            if (transferEncoding == TransferEncoding::Chunked) {
                socketContext->sendToPeer(to_hex_str(chunkLen).append("\r\n"));
            }

            socketContext->sendToPeer(chunk, chunkLen);
            contentLengthSent += chunkLen;

            if (transferEncoding == TransferEncoding::Chunked) {
                socketContext->sendToPeer("\r\n");
                contentLength += chunkLen;
            }
        } else {
            errno = EPIPE;
            deliveryFailed = true;
        }

        return true;
    }

    void MasterRequest::requestPrepared(const std::shared_ptr<MasterRequest>& request) {
        socketContext->requestPrepared(request);
    }

    void MasterRequest::deliverResponse(const std::shared_ptr<MasterRequest>& request, const std::shared_ptr<Response>& response) {
        onResponseReceived(request, response);
    }

    void MasterRequest::deliverResponseParseError(const std::shared_ptr<MasterRequest>& request, const std::string& message) {
        onResponseParseError(request, message);
    }

    void MasterRequest::requestDelivered() {
        if (isConnected()) {
            if (!deliveryFailed && transferEncoding == TransferEncoding::Chunked) {
                std::string completion = "0\r\n";

                if (!trailer.empty()) {
                    for (const auto& [field, value] : trailer) {
                        completion.append(field).append(":").append(value).append("\r\n");
                    }
                }

                completion.append("\r\n");
                socketContext->sendToPeer(completion);
            }

            socketContext->requestDelivered(!deliveryFailed && contentLengthSent == contentLength);
        }
    }

    void MasterRequest::onSourceConnect(core::pipe::Source* source) {
        if (isConnected()) {
            if (socketContext->streamToPeer(source)) {
                executeSendHeader();
                if (!deliveryFailed) {
                    source->start();
                } else {
                    onSourceError(EPIPE);
                }
            } else {
                onSourceError(EPIPE);
            }
        } else {
            stop();
        }
    }

    void MasterRequest::onSourceData(const char* chunk, std::size_t chunkLen) {
        executeSendFragment(chunk, chunkLen);
        if (deliveryFailed) {
            onSourceError(EPIPE);
        }
    }

    void MasterRequest::onSourceEof() {
        if (isConnected()) {
            socketContext->streamEof();

            stop();

            requestDelivered();
        }
    }

    void MasterRequest::onSourceError(int errnum) {
        errno = errnum;
        deliveryFailed = true;

        if (isConnected()) {
            socketContext->streamEof();
        }

        stop();

        if (isConnected()) {
            socketContext->close();
            requestDelivered();
        }
    }

} // namespace web::http::client
