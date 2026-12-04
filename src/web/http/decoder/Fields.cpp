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

#include "web/http/decoder/Fields.h"

#include "core/socket/stream/SocketContext.h"
#include "web/http/ParserLimits.h"

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "web/http/http_utils.h"

#include <cctype>
#include <utility>

#endif // DOXYGEN_SHOULD_SKIP_THIS

namespace web::http::decoder {

    Fields::Fields(core::socket::stream::SocketContext* socketContext,
                   std::set<std::string> fieldsExpected,
                   const web::http::ParserLimits& limits)
        : socketContext(socketContext)
        , fieldsExpected(std::move(fieldsExpected))
        , maxLineLength(limits.maximumHeaderLineBytes)
        , maximumBytes(limits.maximumHeaderBytes)
        , maximumFields(limits.maximumHeaderFields) {
    }

    void Fields::setFieldsExpected(std::set<std::string> fieldsExpected) {
        this->fieldsExpected = std::move(fieldsExpected);
    }

    std::size_t Fields::read() {
        std::size_t consumed = 0;

        if (completed || errorCode != 0) {
            completed = false;
            fields.clear();
            errorCode = 0;
            errorReason = "";
            line.clear();
            totalBytes = 0;
            fieldCount = 0;
            lastButOne = '\0';
            last = '\0';
        }

        std::size_t ret = 0;
        do {
            char ch = '\0';

            ret = socketContext->readFromPeer(&ch, 1);
            consumed += ret;

            if (ret > 0) {
                ++totalBytes;
                if (maximumBytes != 0 && totalBytes > maximumBytes) {
                    errorCode = 431;
                    errorReason = "HTTP header section too large";
                } else if (!line.empty() || ch != ' ') {
                    line += ch;

                    if (maxLineLength == 0 || line.size() <= maxLineLength) {
                        lastButOne = last;
                        last = ch;

                        if (lastButOne == '\r' && last == '\n') {
                            line.pop_back(); // Remove \n
                            line.pop_back(); // Remove \r

                            completed = line.empty();
                            if (!completed) {
                                ++fieldCount;
                                if (maximumFields != 0 && fieldCount > maximumFields) {
                                    errorCode = 431;
                                    errorReason = "Too many HTTP header fields";
                                } else {
                                    splitLine(line);
                                }

                                if (errorCode == 0 && !fieldsExpected.empty() && fields.size() > fieldsExpected.size()) {
                                    errorCode = 400;
                                    errorReason = "Too many fields";
                                }
                            } else if (!fieldsExpected.empty() && fields.size() < fieldsExpected.size()) {
                                errorCode = 400;
                                errorReason = "Too view fields";

                                completed = false;
                            }
                            line.clear();
                            lastButOne = '\0';
                            last = '\0';
                        }
                    } else {
                        errorCode = 431;
                        errorReason = "HTTP header line too long";
                    }
                } else {
                    errorCode = 400;
                    errorReason = "Header Folding";
                }
            }
        } while (ret > 0 && !completed && errorCode == 0);

        return consumed;
    }

    void Fields::splitLine(const std::string& line) {
        const std::size_t colon = line.find(':');

        if (colon == std::string::npos) {
            errorCode = 400;
            errorReason = "Header field missing colon";
            return;
        }

        std::string headerFieldName = line.substr(0, colon);
        std::string value = line.substr(colon + 1);

        if (headerFieldName.empty()) {
            errorCode = 400;
            errorReason = "Header field empty";
        } else if ((std::isblank(static_cast<unsigned char>(headerFieldName.back())) != 0) ||
                   (std::isblank(static_cast<unsigned char>(headerFieldName.front())) != 0)) {
            errorCode = 400;
            errorReason = "White space before or after field";
        } else {
            if (fieldsExpected.empty() || fieldsExpected.contains(headerFieldName)) {
                httputils::str_trimm(value);

                if (!fields.contains(headerFieldName)) {
                    fields.emplace(std::move(headerFieldName), std::move(value));
                } else {
                    fields[headerFieldName] += "," + value;
                }
            } else if (!fieldsExpected.empty() && !fieldsExpected.contains(headerFieldName)) {
                errorCode = 400;
                errorReason = "Field '" + headerFieldName + "' not in expected fields";
            }
        }
    }

    web::http::CiStringMap<std::string>&& Fields::getHeader() {
        return std::move(fields);
    }

    bool Fields::isComplete() const {
        return completed;
    }

    bool Fields::isError() const {
        return errorCode != 0;
    }

    int Fields::getErrorCode() const {
        return errorCode;
    }

    std::string Fields::getErrorReason() const {
        return errorReason;
    }

} // namespace web::http::decoder
