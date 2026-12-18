/*
 * SNode.C - A Slim Toolkit for Network Communication
 * Copyright (C) Volker Christian <me@vchrist.at>
 *               2020, 2021, 2022, 2023, 2024, 2025, 2026
 */

#include "core/socket/SocketAddress.h"
#include "core/socket/stream/SocketConnection.h"
#include "core/socket/stream/SocketContext.h"
#include "support/TestResult.h"
#include "web/http/ParserLimits.h"
#include "web/http/client/ResponseParser.h"
#include "web/http/http_utils.h"
#include "web/http/server/RequestParser.h"

#include <initializer_list>

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include <algorithm>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace {

    class DummySocketAddress : public core::socket::SocketAddress {
    public:
        std::string toString(bool = true) const override {
            return "dummy";
        }
    };

    class BufferSocketConnection : public core::socket::stream::SocketConnection {
    public:
        explicit BufferSocketConnection(std::string input, std::size_t fragmentBytes = 0)
            : SocketConnection(-1, 1, "HttpMessageParserTest", nullptr)
            , input(std::move(input))
            , fragmentBytes(fragmentBytes)
            , released(fragmentBytes == 0 ? this->input.size() : std::min(fragmentBytes, this->input.size())) {
        }

        int getFd() const override {
            return -1;
        }

        bool sendToPeer(const char*, std::size_t) override {
            return true;
        }

        bool streamToPeer(core::pipe::Source*) override {
            return false;
        }

        void streamEof() override {
        }

        std::size_t readFromPeer(char* chunk, std::size_t chunkLen) override {
            const std::size_t available = released - offset;
            const std::size_t toRead = std::min(chunkLen, available);

            if (toRead > 0) {
                std::memcpy(chunk, input.data() + offset, toRead);
                offset += toRead;
            }

            return toRead;
        }

        bool releaseNextFragment() {
            if (released == input.size()) {
                return false;
            }
            released += std::min(fragmentBytes, input.size() - released);
            return true;
        }

        void shutdownRead() override {
        }

        void shutdownWrite() override {
        }

        const core::socket::SocketAddress& getBindAddress() const override {
            return address;
        }

        const core::socket::SocketAddress& getLocalAddress() const override {
            return address;
        }

        const core::socket::SocketAddress& getRemoteAddress() const override {
            return address;
        }

        void close() override {
        }

        void setTimeout(const utils::Timeval&) override {
        }

        void setReadTimeout(const utils::Timeval&) override {
        }

        void setWriteTimeout(const utils::Timeval&) override {
        }

        std::size_t getTotalSent() const override {
            return 0;
        }

        std::size_t getTotalQueued() const override {
            return 0;
        }

        std::size_t getTotalRead() const override {
            return offset;
        }

        std::size_t getTotalProcessed() const override {
            return offset;
        }

    private:
        std::string input;
        std::size_t fragmentBytes;
        std::size_t released;
        std::size_t offset = 0;
        DummySocketAddress address;
    };

    class BufferSocketContext : public core::socket::stream::SocketContext {
    public:
        explicit BufferSocketContext(core::socket::stream::SocketConnection* socketConnection)
            : SocketContext(socketConnection) {
        }

    private:
        void onConnected() override {
        }

        void onDisconnected() override {
        }

        std::size_t onReceivedFromPeer() override {
            return 0;
        }

        bool onSignal(int) override {
            return false;
        }
    };

    std::string bodyToString(const std::vector<char>& body) {
        return std::string(body.begin(), body.end());
    }

    struct RequestParseResult {
        bool started = false;
        bool parsed = false;
        int errorCode = 0;
        std::string errorReason;
        std::optional<web::http::server::Request> request;
        std::size_t consumed = 0;
    };

    struct ResponseParseResult {
        bool started = false;
        bool parsed = false;
        int errorCode = 0;
        std::string errorReason;
        std::vector<char> body;
        std::size_t consumed = 0;
    };

    RequestParseResult parseRequestMessage(const std::string& message,
                                           const web::http::ParserLimits& limits = {},
                                           bool allowChunkedTransfer = true,
                                           std::size_t fragmentBytes = 0) {
        BufferSocketConnection connection(message, fragmentBytes);
        BufferSocketContext context(&connection);
        RequestParseResult result;

        web::http::server::RequestParser parser(
            &context,
            [&result]() {
                result.started = true;
            },
            [&result](web::http::server::Request&& request) {
                result.parsed = true;
                result.request.emplace(std::move(request));
            },
            [&result](int code, const std::string& reason) {
                result.errorCode = code;
                result.errorReason = reason;
            },
            limits,
            allowChunkedTransfer);

        std::size_t consumed = 0;
        do {
            consumed = parser.parse();
            result.consumed += consumed;
        } while (!result.parsed && result.errorCode == 0 && (consumed > 0 || connection.releaseNextFragment()));

        return result;
    }

    ResponseParseResult
    parseResponseMessage(const std::string& message, const web::http::ParserLimits& limits = {}, std::size_t fragmentBytes = 0) {
        BufferSocketConnection connection(message, fragmentBytes);
        BufferSocketContext context(&connection);
        ResponseParseResult result;

        web::http::client::ResponseParser parser(
            &context,
            [&result]() {
                result.started = true;
            },
            [&result](web::http::client::Response& response) {
                result.parsed = true;
                result.body = response.body;
            },
            [&result](int code, const std::string& reason) {
                result.errorCode = code;
                result.errorReason = reason;
            },
            limits);

        std::size_t consumed = 0;
        do {
            consumed = parser.parse();
            result.consumed += consumed;
        } while (!result.parsed && result.errorCode == 0 && (consumed > 0 || connection.releaseNextFragment()));

        return result;
    }

} // namespace

int main() {
    tests::support::TestResult testResult;

    {
        testResult.expectTrue(httputils::splitCommaSeparatedTokens("chunked,") == std::vector<std::string>{"chunked", ""},
                              "comma splitter preserves trailing empty token");
        testResult.expectTrue(httputils::splitCommaSeparatedTokens(",chunked") == std::vector<std::string>{"", "chunked"},
                              "comma splitter preserves leading empty token");
        testResult.expectTrue(httputils::splitCommaSeparatedTokens(",") == std::vector<std::string>{"", ""},
                              "comma splitter preserves all-empty comma list");
        testResult.expectTrue(httputils::splitCommaSeparatedTokens("") == std::vector<std::string>{""},
                              "comma splitter returns one empty token for empty input");
    }

    {
        const RequestParseResult normalGet = parseRequestMessage("GET / HTTP/1.1\r\nHost: example.test\r\n\r\n");
        testResult.expectTrue(normalGet.parsed, "HTTP/1.1 GET with Host still parses");
        for (const std::size_t chunk : {std::size_t{0}, std::size_t{1}}) {
            const auto request = parseRequestMessage("GE\rT / HTTP/1.1\r\nHost: x\r\n\r\n", {}, true, chunk);
            const auto response = parseResponseMessage("HTTP/1.1 20\r0 OK\r\nContent-Length: 0\r\n\r\n", {}, chunk);
            testResult.expectTrue(!request.parsed && request.errorCode == 400, "reject a bare CR within the method");
            testResult.expectTrue(!response.parsed && response.errorCode != 0, "reject a bare CR within the response status");
            testResult.expectTrue(parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", {}, true, chunk).parsed,
                                  "CR and LF can arrive separately");
        }

        const RequestParseResult emptyGenericHeader = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\nX-Empty:\r\n\r\n");
        testResult.expectTrue(emptyGenericHeader.parsed, "request parser allows empty generic header values");

        const RequestParseResult http10Get = parseRequestMessage("GET / HTTP/1.0\r\n\r\n");
        testResult.expectTrue(http10Get.parsed, "HTTP/1.0 request without Host still parses");

        const RequestParseResult missingHost = parseRequestMessage("GET / HTTP/1.1\r\n\r\n");
        testResult.expectTrue(!missingHost.parsed, "HTTP/1.1 request without Host is rejected");
        testResult.expectEqual(400, missingHost.errorCode, "missing Host is bad request");

        const RequestParseResult emptyHost = parseRequestMessage("GET / HTTP/1.1\r\nHost:\r\n\r\n");
        testResult.expectTrue(!emptyHost.parsed, "HTTP/1.1 request with empty Host is rejected");
        testResult.expectEqual(400, emptyHost.errorCode, "empty Host is bad request");

        const RequestParseResult duplicateHost = parseRequestMessage("GET / HTTP/1.1\r\nHost: example.com\r\nHost: other.example\r\n\r\n");
        testResult.expectTrue(!duplicateHost.parsed, "HTTP/1.1 request with duplicate Host is rejected");
        testResult.expectEqual(400, duplicateHost.errorCode, "duplicate Host is bad request");
    }

    {
        const RequestParseResult chunked =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n");
        testResult.expectTrue(chunked.parsed, "request parser accepts Transfer-Encoding chunked");
        testResult.expectTrue(chunked.request && bodyToString(chunked.request->body) == "hello", "request parser decodes chunked body");

        const RequestParseResult chunkExt =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5;foo=bar\r\nhello\r\n0\r\n\r\n");
        testResult.expectTrue(chunkExt.parsed, "chunked decoder accepts and ignores chunk extensions");
        testResult.expectTrue(chunkExt.request && bodyToString(chunkExt.request->body) == "hello",
                              "chunk extension request body is decoded");

        const RequestParseResult trailer =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-Test: yes\r\n\r\n");
        testResult.expectTrue(trailer.parsed, "chunked decoder consumes trailer section after zero chunk");

        const RequestParseResult emptyChunked =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
        testResult.expectTrue(emptyChunked.parsed, "chunked decoder accepts empty chunked body");

        const RequestParseResult badChunkSize =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5xyz\r\nhello\r\n0\r\n\r\n");
        testResult.expectTrue(!badChunkSize.parsed, "chunked decoder rejects chunk-size trailing garbage");
        testResult.expectEqual(400, badChunkSize.errorCode, "invalid chunk syntax is reported as content decoding error");
        testResult.expectTrue(badChunkSize.errorReason == "Invalid chunked transfer encoding", "chunk error identifies transfer encoding");
    }

    {
        // Exercise both public parsers, including pauses at every byte boundary.
        for (const std::size_t fragmentBytes : {std::size_t{0}, std::size_t{1}, std::size_t{7}}) {
            const auto check = [&](const std::string& chunks,
                                   const web::http::ParserLimits& limits,
                                   bool accepted,
                                   int errorCode,
                                   const std::string& label) {
                const auto request = parseRequestMessage(
                    "POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n" + chunks, limits, true, fragmentBytes);
                const auto response =
                    parseResponseMessage("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunks, limits, fragmentBytes);
                testResult.expectTrue(request.parsed == accepted && response.parsed == accepted, label + " acceptance");
                testResult.expectTrue(request.errorCode == errorCode && response.errorCode == errorCode, label + " error");
                if (accepted) {
                    testResult.expectTrue(request.request && bodyToString(request.request->body) == "hello", label + " request body");
                    testResult.expectTrue(bodyToString(response.body) == "hello", label + " response body");
                }
            };
            web::http::ParserLimits limits;
            limits.maximumHeaderLineBytes = 64;
            const std::string line = "5;foo=" + std::string(56, 'x'); // 64 bytes including CRLF.
            check(line.substr(0, line.size() - 1) + "\r\nhello\r\n0\r\n\r\n", limits, true, 0, "chunk line below limit");
            check(line + "\r\nhello\r\n0;done=yes\r\n\r\n", limits, true, 0, "chunk line at limit");
            check(line + "x\r\nhello\r\n0\r\n\r\n", limits, false, 400, "chunk line above limit");
            check(line + "xxx", limits, false, 400, "unterminated oversized chunk line");
            check("5\r\nhello\r\n0;end=" + std::string(57, 'x') + "\r\n\r\n", limits, false, 400, "oversized final chunk line");
            limits.maximumHeaderLineBytes = 0;
            check("5;foo=" + std::string(9000, 'x') + "\r\nhello\r\n0\r\n\r\n", limits, true, 0, "explicit unlimited line");
            limits = {};
            check("5;foo=" + std::string(8192, 'x') + "\r\nhello\r\n0\r\n\r\n", limits, false, 400, "default line limit");
            for (const std::string token : {"", "xyz", "-1", "+1", "0x5", "5xyz"}) {
                check(token + ";foo=bar\r\n", limits, false, 400, "invalid size " + token);
            }
            check("1" + std::string(sizeof(std::size_t) * 2, '0') + ";foo=bar\r\n", limits, false, 400, "size overflow");
            limits.maximumBodyBytes = 4;
            check(std::string(sizeof(std::size_t) * 2, 'f') + ";foo=bar\r\n", limits, false, 413, "maximum representable chunk size");
            check("5;foo=bar\r\nhello\r\n0\r\n\r\n", limits, false, 413, "body limit with extension");
            check("3;foo=bar\r\nhel\r\n2;foo=bar\r\nlo\r\n0\r\n\r\n", limits, false, 413, "cumulative body limit with extensions");
        }
    }

    {
        const std::vector<std::string> invalidTransferEncodings = {
            "xchunked", "chunkedx", "gzip", "chunked, gzip", "gzip, chunked", "chunked, chunked", "chunked,", ",chunked", "gzip,", ",", ""};
        for (const std::string& transferEncoding : invalidTransferEncodings) {
            const RequestParseResult result =
                parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: " + transferEncoding + "\r\n\r\n");
            testResult.expectTrue(!result.parsed, "request parser rejects unsupported or malformed Transfer-Encoding: " + transferEncoding);
            testResult.expectTrue(result.errorCode == 400 || result.errorCode == 501, "Transfer-Encoding rejection is deterministic");
        }

        const RequestParseResult teCl =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n0\r\n\r\n");
        testResult.expectTrue(!teCl.parsed, "request parser rejects Transfer-Encoding with Content-Length");
        testResult.expectEqual(400, teCl.errorCode, "TE plus CL is bad request");
    }

    {
        const RequestParseResult cl = parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello");
        testResult.expectTrue(cl.parsed && cl.request && bodyToString(cl.request->body) == "hello", "Content-Length body parses");

        const RequestParseResult duplicateCl =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\nhello");
        testResult.expectTrue(duplicateCl.parsed && duplicateCl.request && bodyToString(duplicateCl.request->body) == "hello",
                              "identical duplicate Content-Length parses");

        const RequestParseResult listCl = parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5, 5\r\n\r\nhello");
        testResult.expectTrue(listCl.parsed && listCl.request && bodyToString(listCl.request->body) == "hello",
                              "identical listed Content-Length parses");

        const std::vector<std::string> invalidContentLengths = {
            "5,6", "abc", "", "5x", "-1", "1 2", "184467440737095516160000", "5,", ",5", ","};
        for (const std::string& contentLength : invalidContentLengths) {
            const RequestParseResult result =
                parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: " + contentLength + "\r\n\r\n");
            testResult.expectTrue(!result.parsed, "request parser rejects invalid Content-Length: " + contentLength);
            testResult.expectEqual(400, result.errorCode, "invalid Content-Length is bad request");
        }

        const RequestParseResult conflictCl =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello!");
        testResult.expectTrue(!conflictCl.parsed, "request parser rejects conflicting duplicate Content-Length");
        testResult.expectEqual(400, conflictCl.errorCode, "conflicting Content-Length is bad request");
    }

    {
        BufferSocketConnection connection("POST / HTTP/1.1\r\nHost: x\r\n\r\nGET /next HTTP/1.1\r\nHost: x\r\n\r\n");
        BufferSocketContext context(&connection);
        int parsedCount = 0;
        std::vector<std::string> urls;
        web::http::server::RequestParser parser(
            &context,
            []() {
            },
            [&parsedCount, &urls](web::http::server::Request&& request) {
                ++parsedCount;
                urls.emplace_back(request.url);
            },
            [](int, const std::string&) {
            });
        parser.parse();
        parser.parse();
        testResult.expectEqual(2, parsedCount, "request without length does not consume pipelined request as body");
        testResult.expectTrue(urls.size() == 2 && urls[0] == "/" && urls[1] == "/next",
                              "pipelined request after body-less request remains parseable");
    }

    {
        testResult.expectTrue(httputils::headerHasToken("close", "close"), "Connection close token is recognized");
        testResult.expectTrue(!httputils::headerHasToken("xclose", "close"), "Connection xclose does not match close");
        testResult.expectTrue(!httputils::headerHasToken("keep-alivex", "keep-alive"), "Connection keep-alivex does not match keep-alive");
        testResult.expectTrue(httputils::headerHasToken("keep-alive, close", "close") &&
                                  httputils::headerHasToken("keep-alive, close", "keep-alive"),
                              "Connection comma tokens parse exactly when close and keep-alive are present");
    }

    {
        web::http::CiStringMap<std::string> headers;
        headers.emplace("Content-Type", "text/plain");
        testResult.expectTrue(headers.find("content-type") != headers.end(), "HTTP header map lookup is case-insensitive");
        testResult.expectTrue(headers["CONTENT-TYPE"] == "text/plain", "HTTP header map retrieves values case-insensitively");
        testResult.expectTrue(headers.find("Missing") == headers.end(), "HTTP header map reports missing headers");
    }

    {
        BufferSocketConnection connection("POST /items/search?q=snode%2Ec&empty= HTTP/1.1\r\nHost: example.test\r\nX-Test: one\r\nx-test: "
                                          "two\r\nContent-Length: 7\r\n\r\npayload");
        BufferSocketContext context(&connection);
        bool started = false;
        bool parsed = false;
        int errorCode = 0;
        std::string errorReason;
        std::optional<web::http::server::Request> parsedRequest;

        web::http::server::RequestParser parser(
            &context,
            [&started]() {
                started = true;
            },
            [&parsed, &parsedRequest](web::http::server::Request&& request) {
                parsed = true;
                parsedRequest.emplace(std::move(request));
            },
            [&errorCode, &errorReason](int code, const std::string& reason) {
                errorCode = code;
                errorReason = reason;
            });

        parser.parse();

        testResult.expectTrue(started, "request parser emits start callback");
        testResult.expectTrue(parsed, "request parser emits parsed callback");
        testResult.expectEqual(0, errorCode, "request parser does not emit an error");
        testResult.expectTrue(errorReason.empty(), "request parser leaves error reason empty on success");
        testResult.expectTrue(parsedRequest->method == "POST", "request parser captures method");
        testResult.expectTrue(parsedRequest->url == "/items/search?q=snode%2Ec&empty=", "request parser captures request target");
        testResult.expectTrue(parsedRequest->httpVersion == "HTTP/1.1", "request parser captures HTTP version token");
        testResult.expectEqual(1, parsedRequest->httpMajor, "request parser captures HTTP major version");
        testResult.expectEqual(1, parsedRequest->httpMinor, "request parser captures HTTP minor version");
        testResult.expectTrue(parsedRequest->query("q") == "snode.c", "request parser decodes exposed query values");
        testResult.expectTrue(parsedRequest->query("empty").empty(), "request parser exposes empty query values as empty strings");
        testResult.expectTrue(parsedRequest->get("host") == "example.test", "request parser exposes headers case-insensitively");
        testResult.expectTrue(parsedRequest->get("X-Test") == "one,two", "request parser combines repeated headers with a comma");
        testResult.expectTrue(parsedRequest->get("missing").empty(), "request parser returns an empty string for missing headers");
        testResult.expectTrue(bodyToString(parsedRequest->body) == "payload", "request parser captures Content-Length body");
    }

    {
        BufferSocketConnection connection(
            "HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nSet-Cookie: sid=abc; Path=/\r\nContent-Length: 2\r\n\r\n{}");
        BufferSocketContext context(&connection);
        bool started = false;
        bool parsed = false;
        int errorCode = 0;
        std::string errorReason;
        web::http::client::Response* parsedResponse = nullptr;

        web::http::client::ResponseParser parser(
            &context,
            [&started]() {
                started = true;
            },
            [&parsed, &parsedResponse](web::http::client::Response& response) {
                parsed = true;
                parsedResponse = &response;
            },
            [&errorCode, &errorReason](int code, const std::string& reason) {
                errorCode = code;
                errorReason = reason;
            });

        parser.parse();

        testResult.expectTrue(started, "response parser emits start callback");
        testResult.expectTrue(parsed, "response parser emits parsed callback");
        testResult.expectEqual(0, errorCode, "response parser does not emit an error");
        testResult.expectTrue(errorReason.empty(), "response parser leaves error reason empty on success");
        testResult.expectTrue(parsedResponse != nullptr, "response parser provides a response object");
        if (parsedResponse != nullptr) {
            testResult.expectTrue(parsedResponse->httpVersion == "HTTP/1.1", "response parser captures HTTP version token");
            testResult.expectEqual(1, parsedResponse->httpMajor, "response parser captures HTTP major version");
            testResult.expectEqual(1, parsedResponse->httpMinor, "response parser captures HTTP minor version");
            testResult.expectTrue(parsedResponse->statusCode == "201", "response parser captures status code");
            testResult.expectTrue(parsedResponse->reason == "Created", "response parser captures reason phrase");
            testResult.expectTrue(parsedResponse->get("content-type") == "application/json",
                                  "response parser exposes headers case-insensitively");
            testResult.expectTrue(parsedResponse->get("set-cookie").empty(), "response parser removes Set-Cookie from plain headers");
            testResult.expectTrue(parsedResponse->cookie("sid") == "abc",
                                  "response parser exposes Set-Cookie values through cookie lookup");
            testResult.expectTrue(parsedResponse->get("missing").empty(), "response parser returns an empty string for missing headers");
            testResult.expectTrue(bodyToString(parsedResponse->body) == "{}", "response parser captures Content-Length body");
        }
    }

    {
        const RequestParseResult malformedLine = parseRequestMessage("GET example.test HTTP/1.1\r\n\r\n");
        testResult.expectTrue(malformedLine.started, "request parser starts before rejecting malformed request target");
        testResult.expectTrue(!malformedLine.parsed, "request parser does not parse malformed request target");
        testResult.expectEqual(400, malformedLine.errorCode, "request parser reports malformed request target as bad request");
        testResult.expectTrue(!malformedLine.errorReason.empty(), "request parser supplies an error reason for malformed request target");

        const RequestParseResult unsupportedVersion = parseRequestMessage("GET / HTTP/2.0\r\n\r\n");
        testResult.expectTrue(unsupportedVersion.started, "request parser starts before rejecting unsupported HTTP version");
        testResult.expectTrue(!unsupportedVersion.parsed, "request parser does not parse unsupported HTTP version");
        testResult.expectEqual(505, unsupportedVersion.errorCode, "request parser reports unsupported HTTP version");
        testResult.expectTrue(!unsupportedVersion.errorReason.empty(),
                              "request parser supplies an error reason for unsupported HTTP version");

        const RequestParseResult malformedHeader = parseRequestMessage("GET / HTTP/1.1\r\n : value\r\n\r\n");
        testResult.expectTrue(malformedHeader.started, "request parser starts before rejecting malformed header whitespace");
        testResult.expectTrue(!malformedHeader.parsed, "request parser does not parse malformed header whitespace");
        testResult.expectEqual(400, malformedHeader.errorCode, "request parser reports malformed header whitespace as bad request");
        testResult.expectTrue(!malformedHeader.errorReason.empty(),
                              "request parser supplies an error reason for malformed header whitespace");

        const RequestParseResult missingColon = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\nBadHeaderWithoutColon\r\n\r\n");
        testResult.expectTrue(!missingColon.parsed, "request header line without colon is rejected");
        testResult.expectEqual(400, missingColon.errorCode, "missing request header colon is bad request");

        const RequestParseResult invalidContentLength =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: example.test\r\nContent-Length: nope\r\n\r\n");
        testResult.expectTrue(invalidContentLength.started, "request parser starts before rejecting invalid Content-Length");
        testResult.expectTrue(!invalidContentLength.parsed, "request parser does not parse invalid Content-Length");
        testResult.expectEqual(400, invalidContentLength.errorCode, "request parser reports invalid Content-Length as bad request");
        testResult.expectTrue(!invalidContentLength.errorReason.empty(),
                              "request parser supplies an error reason for invalid Content-Length");

        const RequestParseResult incompleteBody =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: example.test\r\nContent-Length: 7\r\n\r\nabc");
        testResult.expectTrue(incompleteBody.started, "request parser starts incomplete body message");
        testResult.expectTrue(!incompleteBody.parsed, "request parser leaves incomplete body unparsed without EOF error semantics");
        testResult.expectEqual(
            0, incompleteBody.errorCode, "request parser does not invent an error for incomplete body at buffer boundary");
        testResult.expectTrue(incompleteBody.errorReason.empty(), "request parser leaves error reason empty for incomplete body boundary");

        const RequestParseResult emptyInput = parseRequestMessage("");
        testResult.expectTrue(emptyInput.started, "request parser start callback runs for empty input parse attempt");
        testResult.expectTrue(!emptyInput.parsed, "request parser does not parse empty input");
        testResult.expectEqual(0, emptyInput.errorCode, "request parser does not invent an error for empty input boundary");
        testResult.expectTrue(emptyInput.errorReason.empty(), "request parser leaves error reason empty for empty input boundary");
    }

    {
        const ResponseParseResult malformedLine = parseResponseMessage("NOTHTTP 200 OK\r\n\r\n");
        testResult.expectTrue(malformedLine.started, "response parser starts before rejecting malformed status line");
        testResult.expectTrue(!malformedLine.parsed, "response parser does not parse malformed status line");
        testResult.expectEqual(400, malformedLine.errorCode, "response parser reports malformed status line as bad response");
        testResult.expectTrue(!malformedLine.errorReason.empty(), "response parser supplies an error reason for malformed status line");

        const ResponseParseResult unsupportedVersion = parseResponseMessage("HTTP/2.0 200 OK\r\n\r\n");
        testResult.expectTrue(unsupportedVersion.started, "response parser starts before rejecting unsupported HTTP version");
        testResult.expectTrue(!unsupportedVersion.parsed, "response parser does not parse unsupported HTTP version");
        testResult.expectEqual(400, unsupportedVersion.errorCode, "response parser reports unsupported HTTP version as bad response");
        testResult.expectTrue(!unsupportedVersion.errorReason.empty(),
                              "response parser supplies an error reason for unsupported HTTP version");

        const ResponseParseResult unknownStatusCode = parseResponseMessage("HTTP/1.1 999 Unknown\r\n\r\n");
        testResult.expectTrue(unknownStatusCode.started, "response parser starts before rejecting unknown status code");
        testResult.expectTrue(!unknownStatusCode.parsed, "response parser does not parse unknown status code");
        testResult.expectEqual(400, unknownStatusCode.errorCode, "response parser reports unknown status code as bad response");
        testResult.expectTrue(!unknownStatusCode.errorReason.empty(), "response parser supplies an error reason for unknown status code");

        const ResponseParseResult malformedHeader = parseResponseMessage("HTTP/1.1 200 OK\r\n : value\r\n\r\n");
        testResult.expectTrue(malformedHeader.started, "response parser starts before rejecting malformed header whitespace");
        testResult.expectTrue(!malformedHeader.parsed, "response parser does not parse malformed header whitespace");
        testResult.expectEqual(400, malformedHeader.errorCode, "response parser reports malformed header whitespace as bad response");
        testResult.expectTrue(!malformedHeader.errorReason.empty(),
                              "response parser supplies an error reason for malformed header whitespace");

        const ResponseParseResult missingColon = parseResponseMessage("HTTP/1.1 200 OK\r\nBadHeaderWithoutColon\r\n\r\n");
        testResult.expectTrue(!missingColon.parsed, "response header line without colon is rejected");
        testResult.expectEqual(400, missingColon.errorCode, "missing response header colon is bad response");

        const ResponseParseResult invalidContentLength = parseResponseMessage("HTTP/1.1 200 OK\r\nContent-Length: nope\r\n\r\n");
        testResult.expectTrue(invalidContentLength.started, "response parser starts before rejecting invalid Content-Length");
        testResult.expectTrue(!invalidContentLength.parsed, "response parser does not parse invalid Content-Length");
        testResult.expectEqual(400, invalidContentLength.errorCode, "response parser reports invalid Content-Length as bad response");
        testResult.expectTrue(!invalidContentLength.errorReason.empty(),
                              "response parser supplies an error reason for invalid Content-Length");

        const ResponseParseResult incompleteBody = parseResponseMessage("HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\nabc");
        testResult.expectTrue(incompleteBody.started, "response parser starts incomplete body message");
        testResult.expectTrue(!incompleteBody.parsed, "response parser leaves incomplete body unparsed without EOF error semantics");
        testResult.expectEqual(
            0, incompleteBody.errorCode, "response parser does not invent an error for incomplete body at buffer boundary");
        testResult.expectTrue(incompleteBody.errorReason.empty(), "response parser leaves error reason empty for incomplete body boundary");

        const ResponseParseResult emptyInput = parseResponseMessage("");
        testResult.expectTrue(emptyInput.started, "response parser start callback runs for empty input parse attempt");
        testResult.expectTrue(!emptyInput.parsed, "response parser does not parse empty input");
        testResult.expectEqual(0, emptyInput.errorCode, "response parser does not invent an error for empty input boundary");
        testResult.expectTrue(emptyInput.errorReason.empty(), "response parser leaves error reason empty for empty input boundary");
    }

    {
        const web::http::ParserLimits defaults;
        testResult.expectEqual(std::size_t{8192}, defaults.maximumStartLineBytes, "HTTP start-line size default");
        testResult.expectEqual(std::size_t{8192}, defaults.maximumHeaderLineBytes, "HTTP header-line default remains 8192 bytes");
        testResult.expectEqual(std::size_t{65536}, defaults.maximumHeaderBytes, "HTTP header section default");
        testResult.expectEqual(std::size_t{100}, defaults.maximumHeaderFields, "HTTP header field count default");
        testResult.expectEqual(std::size_t{8388608}, defaults.maximumBodyBytes, "HTTP body size default");
        const std::string longRequest = "GET /" + std::string(8192, 'x') + " HTTP/1.1\r\nHost: x\r\n\r\n";
        testResult.expectEqual(431, parseRequestMessage(longRequest, defaults).errorCode, "default start line is bounded");
        web::http::ParserLimits unlimited;
        unlimited.maximumStartLineBytes = 0;
        testResult.expectTrue(parseRequestMessage(longRequest, unlimited).parsed, "explicit zero removes the start-line limit");

        web::http::ParserLimits limits;
        limits.maximumStartLineBytes = 16;
        testResult.expectTrue(parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits).parsed,
                              "request start line at configured boundary parses");
        limits.maximumStartLineBytes = 15;
        const RequestParseResult oversizedRequestLine = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits);
        testResult.expectTrue(!oversizedRequestLine.parsed && oversizedRequestLine.errorCode == 431,
                              "server request parser rejects an oversized start line");

        limits = {};
        limits.maximumStartLineBytes = 17;
        testResult.expectTrue(parseResponseMessage("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", limits).parsed,
                              "response start line at configured boundary parses");
        limits.maximumStartLineBytes = 16;
        const ResponseParseResult oversizedResponseLine = parseResponseMessage("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", limits);
        testResult.expectTrue(!oversizedResponseLine.parsed && oversizedResponseLine.errorCode == 431,
                              "client response parser uses the shared start-line limit");

        limits.maximumStartLineBytes = 16;
        const RequestParseResult embeddedCarriageReturns = parseRequestMessage("GET \r\r\r\r/ HTTP/1.1\r\nHost: x\r\n\r\n", limits);
        testResult.expectTrue(!embeddedCarriageReturns.parsed && embeddedCarriageReturns.errorCode == 400,
                              "malformed CR is rejected before the start-line limit is reached");
        limits.maximumStartLineBytes = 14;
        const auto excessCR = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits, true, 1);
        testResult.expectTrue(!excessCR.parsed && excessCR.errorCode == 431, "CR counts against the start-line wire limit");
    }

    {
        web::http::ParserLimits limits;
        limits.maximumHeaderLineBytes = 9;
        testResult.expectTrue(parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits).parsed,
                              "header line at configured byte boundary parses");
        limits.maximumHeaderLineBytes = 8;
        const RequestParseResult oversizedHeaderLine = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits);
        testResult.expectTrue(!oversizedHeaderLine.parsed && oversizedHeaderLine.errorCode == 431,
                              "server request parser rejects an oversized header line");

        limits = {};
        limits.maximumHeaderBytes = 11;
        testResult.expectTrue(parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits).parsed,
                              "header section at configured byte boundary parses");
        limits.maximumHeaderBytes = 10;
        const RequestParseResult oversizedHeaders = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\n\r\n", limits);
        testResult.expectTrue(!oversizedHeaders.parsed && oversizedHeaders.errorCode == 431,
                              "server request parser rejects an oversized header section");

        limits = {};
        limits.maximumHeaderFields = 2;
        testResult.expectTrue(parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\nX-Test: yes\r\n\r\n", limits).parsed,
                              "configured header-field boundary accepts the exact count");
        limits.maximumHeaderFields = 1;
        const RequestParseResult tooManyHeaders = parseRequestMessage("GET / HTTP/1.1\r\nHost: x\r\nX-Test: yes\r\n\r\n", limits);
        testResult.expectTrue(!tooManyHeaders.parsed && tooManyHeaders.errorCode == 431,
                              "configured header-field limit counts physical fields");

        limits = {};
        limits.maximumHeaderFields = 1;
        const ResponseParseResult clientTooManyHeaders =
            parseResponseMessage("HTTP/1.1 200 OK\r\nX-One: 1\r\nX-Two: 2\r\nContent-Length: 0\r\n\r\n", limits);
        testResult.expectTrue(!clientTooManyHeaders.parsed && clientTooManyHeaders.errorCode == 431,
                              "client response parser uses the shared header-field limit");
    }

    {
        web::http::ParserLimits limits;
        limits.maximumBodyBytes = 5;
        testResult.expectTrue(parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello", limits).parsed,
                              "Content-Length body at configured boundary parses");
        limits.maximumBodyBytes = 4;
        const RequestParseResult oversizedIdentity =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello", limits);
        testResult.expectTrue(!oversizedIdentity.parsed && oversizedIdentity.errorCode == 413,
                              "server rejects oversized Content-Length before allocating the body");

        limits.maximumBodyBytes = 5;
        testResult.expectTrue(
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n", limits).parsed,
            "chunked body at configured boundary parses");
        limits.maximumBodyBytes = 4;
        const RequestParseResult oversizedChunk =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n", limits);
        testResult.expectTrue(!oversizedChunk.parsed && oversizedChunk.errorCode == 413,
                              "server rejects a declared chunk larger than the remaining body allowance");

        limits.maximumBodyBytes = 5;
        const RequestParseResult oversizedFragmentedBody = parseRequestMessage(
            "POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n", limits);
        testResult.expectTrue(!oversizedFragmentedBody.parsed && oversizedFragmentedBody.errorCode == 413,
                              "server enforces the body limit cumulatively across chunks");

        limits.maximumBodyBytes = 4;
        const ResponseParseResult oversizedClientBody = parseResponseMessage("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello", limits);
        testResult.expectTrue(!oversizedClientBody.parsed && oversizedClientBody.errorCode == 413,
                              "client response parser uses the shared Content-Length body limit");

        const ResponseParseResult oversizedCloseDelimited = parseResponseMessage("HTTP/1.0 200 OK\r\n\r\nhello", limits);
        testResult.expectTrue(!oversizedCloseDelimited.parsed && oversizedCloseDelimited.errorCode == 413,
                              "client bounds close-delimited response bodies incrementally");

        const RequestParseResult disabledChunked =
            parseRequestMessage("POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", {}, false);
        testResult.expectTrue(!disabledChunked.parsed && disabledChunked.errorCode == 501,
                              "server policy can disable chunked request transfer encoding");
    }

    {
        web::http::CiStringMap<std::string> headers;
        headers.emplace("Content-Length", "5");
        headers.emplace("Content-Type", "text/plain");
        web::http::CiStringMap<std::string> trailers;
        trailers.emplace("Expires", "never");
        web::http::CiStringMap<std::string> cookies;
        cookies.emplace("sid", "abc");
        const std::vector<char> body{'h', 'e', 'l', 'l', 'o'};

        const std::string formattedRequest =
            httputils::toString("POST", "/submit", "HTTP/1.1", {{"q", "snode.c"}}, headers, trailers, cookies, body);
        testResult.expectTrue(formattedRequest.find("Request") != std::string::npos, "request formatter includes request section label");
        testResult.expectTrue(formattedRequest.find("Method") != std::string::npos && formattedRequest.find("POST") != std::string::npos,
                              "request formatter includes method");
        testResult.expectTrue(formattedRequest.find("Url") != std::string::npos && formattedRequest.find("/submit") != std::string::npos,
                              "request formatter includes URL");
        testResult.expectTrue(formattedRequest.find("Version") != std::string::npos &&
                                  formattedRequest.find("HTTP/1.1") != std::string::npos,
                              "request formatter includes HTTP version");
        testResult.expectTrue(formattedRequest.find("Content-Length") != std::string::npos &&
                                  formattedRequest.find("5") != std::string::npos,
                              "request formatter includes headers");
        testResult.expectTrue(formattedRequest.find("sid") != std::string::npos && formattedRequest.find("abc") != std::string::npos,
                              "request formatter includes cookies");
        testResult.expectTrue(formattedRequest.find("Body") != std::string::npos, "request formatter includes body section");

        web::http::CiStringMap<web::http::CookieOptions> responseCookies;
        responseCookies.emplace("sid", web::http::CookieOptions("abc", {{"Path", "/"}}));
        const std::string formattedResponse = httputils::toString("HTTP/1.1", "201", "Created", headers, responseCookies, body);
        testResult.expectTrue(formattedResponse.find("Response") != std::string::npos,
                              "response formatter includes response section label");
        testResult.expectTrue(formattedResponse.find("Version") != std::string::npos &&
                                  formattedResponse.find("HTTP/1.1") != std::string::npos,
                              "response formatter includes HTTP version");
        testResult.expectTrue(formattedResponse.find("Status") != std::string::npos && formattedResponse.find("201") != std::string::npos,
                              "response formatter includes status code");
        testResult.expectTrue(formattedResponse.find("Reason") != std::string::npos &&
                                  formattedResponse.find("Created") != std::string::npos,
                              "response formatter includes reason phrase");
        testResult.expectTrue(formattedResponse.find("Content-Type") != std::string::npos &&
                                  formattedResponse.find("text/plain") != std::string::npos,
                              "response formatter includes headers");
        testResult.expectTrue(formattedResponse.find("Path=/") != std::string::npos, "response formatter includes cookie options");
        testResult.expectTrue(formattedResponse.find("Body") != std::string::npos, "response formatter includes body section");
    }

    return testResult.processResult();
}
