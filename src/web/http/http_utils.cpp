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

#ifndef DOXYGEN_SHOULD_SKIP_THIS

#include "web/http/http_utils.h"

#include "utils/hexdump.h"
#include "utils/system/time.h"
#include "web/http/CiStringMap.h"
#include "web/http/CookieOptions.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <sys/stat.h>
#include <system_error>
#include <utility>

#endif /* DOXYGEN_SHOULD_SKIP_THIS */

namespace httputils {

    static int from_hex(int ch) {
        return isdigit(ch) != 0 ? ch - '0' : tolower(ch) - 'a' + 10;
    }

    std::string url_decode(const std::string& text) {
        std::string escaped;

        for (std::string::const_iterator i = text.begin(), n = text.end(); i != n; ++i) {
            const std::string::value_type c = (*i);

            if (c == '%') {
                if ((i[1] != 0) && (i[2] != 0)) {
                    escaped += static_cast<char>(from_hex(i[1]) << 4 | from_hex(i[2]));
                    i += 2;
                }
            } else if (c == '+') {
                escaped += ' ';
            } else {
                escaped += c;
            }
        }

        return escaped;
    }

    std::string url_encode(const std::string& text) {
        std::ostringstream escaped;
        escaped.fill('0'); // cppcheck-suppress ignoredReturnValue
        escaped << std::hex;

        for (const char character : text) {
            const auto c = static_cast<unsigned char>(character);
            if (((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) || c == '-' || c == '_' || c == '.' ||
                c == '~') {
                escaped << c;
            } else {
                escaped << std::uppercase;
                escaped << '%' << std::setw(2) << static_cast<unsigned int>(c);
                escaped << std::nouppercase;
            }
        }

        return std::move(escaped).str();
    }

    std::string& str_trimm(std::string& text) {
        text.erase(text.find_last_not_of(" \t") + 1);
        text.erase(0, text.find_first_not_of(" \t"));

        return text;
    }

    std::vector<std::string> splitCommaSeparatedTokens(const std::string& value) {
        std::vector<std::string> tokens;
        std::size_t start = 0;

        while (true) {
            const std::size_t comma = value.find(',', start);
            std::string token = value.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            str_trimm(token);
            tokens.emplace_back(std::move(token));

            if (comma == std::string::npos) {
                break;
            }

            start = comma + 1;
        }

        return tokens;
    }

    bool tokenEquals(const std::string& value, const std::string& token) {
        if (value.size() != token.size()) {
            return false;
        }

        return std::equal(value.begin(), value.end(), token.begin(), [](unsigned char a, unsigned char b) {
            return std::tolower(a) == std::tolower(b);
        });
    }

    bool headerHasToken(const std::string& value, const std::string& token) {
        const std::vector<std::string> tokens = splitCommaSeparatedTokens(value);

        return std::any_of(tokens.begin(), tokens.end(), [&token](const std::string& headerToken) {
            return tokenEquals(headerToken, token);
        });
    }

    ContentLengthParseResult parseContentLength(const web::http::CiStringMap<std::string>& headers, std::size_t& out) {
        if (!headers.contains("Content-Length")) {
            return ContentLengthParseResult::Absent;
        }

        bool haveValue = false;
        std::size_t expected = 0;

        for (std::string value : splitCommaSeparatedTokens(headers.at("Content-Length"))) {
            if (value.empty()) {
                return ContentLengthParseResult::Invalid;
            }

            unsigned long long parsed = 0;
            const char* first = value.data();
            const char* last = value.data() + value.size();
            const auto [ptr, ec] = std::from_chars(first, last, parsed, 10);
            if (ec != std::errc{} || ptr != last || static_cast<unsigned long long>(static_cast<std::size_t>(parsed)) != parsed) {
                return ContentLengthParseResult::Invalid;
            }

            const std::size_t length = static_cast<std::size_t>(parsed);
            if (haveValue && length != expected) {
                return ContentLengthParseResult::Invalid;
            }
            expected = length;
            haveValue = true;
        }

        if (!haveValue) {
            return ContentLengthParseResult::Invalid;
        }

        out = expected;
        return ContentLengthParseResult::Valid;
    }

    std::pair<std::string, std::string> str_split(const std::string& base, char c_middle) {
        std::pair<std::string, std::string> split;

        const unsigned long middle = base.find_first_of(c_middle);

        split.first = base.substr(0, middle);

        if (middle != std::string::npos) {
            split.second = base.substr(middle + 1);
        }

        return split;
    }

    std::pair<std::string, std::string> str_split_last(const std::string& base, char c_middle) {
        std::pair<std::string, std::string> split;

        const unsigned long middle = base.find_last_of(c_middle);

        split.first = base.substr(0, middle);

        if (middle != std::string::npos) {
            split.second = base.substr(middle + 1);
        }

        return split;
    }

    std::string to_http_date(struct tm* tm) {
        char buf[100];

        if (tm == nullptr) {
            const time_t now = utils::system::time(nullptr);
            tm = utils::system::gmtime(&now);
        } else {
            const time_t time = utils::system::mktime(tm);
            tm = utils::system::gmtime(&time);
        }

        (void) strftime(buf, sizeof buf, "%a, %d %b %Y %H:%M:%S %Z", tm);
        errno = 0; // Errno can be modified by strftime even though there is no error

        return std::string(buf);
    }

    struct tm from_http_date(const std::string& http_date) {
        struct tm tm{};

        strptime(http_date.c_str(), "%a, %d %b %Y %H:%M:%S", &tm);
        tm.tm_zone = "GMT";

        return tm;
    }

    std::string file_mod_http_date(const std::string& filePath) {
        char buf[100];

        struct stat attrib{};
        stat(filePath.c_str(), &attrib); // TODO: to core::system

        (void) strftime(buf, sizeof buf, "%a, %d %b %Y %H:%M:%S %Z", gmtime(&(attrib.st_mtime))); // TODO: to core::system
        errno = 0; // Errno can be modified by strftime even though there is no error

        return std::string(buf);
    }

    std::string::iterator to_lower(std::string& string) {
        return std::transform(string.begin(), string.end(), string.begin(), ::tolower);
    }

    namespace {
        std::string renderRequest(const std::string& method,
                                  const std::string& url,
                                  const std::string& version,
                                  const std::map<std::string, std::string>& queries,
                                  const web::http::CiStringMap<std::string>& header,
                                  const web::http::CiStringMap<std::string>& trailer,
                                  const web::http::CiStringMap<std::string>& cookies,
                                  const std::vector<char>& body,
                                  const utils::HexDumpPalette& palette) {
            const int prefixLength = 9;
            int keyLength = 0;

            for (const auto& [key, value] : queries) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }
            for (const auto& [key, value] : header) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }
            for (const auto& [key, value] : trailer) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }
            for (const auto& [key, value] : cookies) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }

            std::stringstream requestStream;

            requestStream << std::setw(prefixLength) << "Request"
                          << ": " << std::setw(keyLength) << "Method"
                          << " : " << method << "\n";
            requestStream << std::setw(prefixLength) << ""
                          << ": " << std::setw(keyLength) << "Url"
                          << " : " << url << "\n";
            requestStream << std::setw(prefixLength) << ""
                          << ": " << std::setw(keyLength) << "Version"
                          << " : " << version << "\n";

            std::string prefix;

            if (!queries.empty()) {
                prefix = "Queries";
                for (const auto& [query, value] : queries) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << query << " : " << value << "\n";
                    prefix = "";
                }
            }

            if (!header.empty()) {
                prefix = "Header";
                for (const auto& [field, value] : header) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << field << " : " << value << "\n";
                    prefix = "";
                }
            }

            if (!trailer.empty()) {
                prefix = "Trailer";
                for (const auto& [field, value] : trailer) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << field << " : " << value << "\n";
                    prefix = "";
                }
            }

            if (!cookies.empty()) {
                prefix = "Cookies";
                for (const auto& [cookie, value] : cookies) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << cookie << " : " << value << "\n";
                    prefix = "";
                }
            }

            if (!body.empty()) {
                prefix = "Body";
                requestStream << std::setw(prefixLength) << prefix << ":\n"
                              << utils::hexDump(body.data(), body.size(), 0, false, palette) << "\n";
            }

            std::string string = std::move(requestStream).str();
            if (!string.empty()) {
                string.pop_back();
            }

            return string;
        }

        std::string renderResponse(const std::string& version,
                                   const std::string& statusCode,
                                   const std::string& reason,
                                   const web::http::CiStringMap<std::string>& header,
                                   const web::http::CiStringMap<web::http::CookieOptions>& cookies,
                                   const std::vector<char>& body,
                                   const utils::HexDumpPalette& palette) {
            const int prefixLength = 9;
            int keyLength = 0;

            for (const auto& [key, value] : header) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }
            for (const auto& [key, value] : cookies) {
                keyLength = std::max(keyLength, static_cast<int>(key.size()));
            }

            std::stringstream requestStream;

            requestStream << std::setw(prefixLength) << "Response"
                          << ": " << std::setw(keyLength) << "Version"
                          << " : " << version << "\n";
            requestStream << std::setw(prefixLength) << ""
                          << ": " << std::setw(keyLength) << "Status"
                          << " : " << statusCode << "\n";
            requestStream << std::setw(prefixLength) << ""
                          << ": " << std::setw(keyLength) << "Reason"
                          << " : " << reason << "\n";

            std::string prefix;

            if (!header.empty()) {
                prefix = "Header";
                for (const auto& [field, value] : header) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << field << " : " << value << "\n";
                    prefix = "";
                }
            }

            if (!cookies.empty()) {
                prefix = "Cookies";
                for (const auto& [cookie, options] : cookies) {
                    requestStream << std::setw(prefixLength) << prefix << ": " << std::setw(keyLength) << cookie << " : "
                                  << options.getValue() << "\n";
                    for (const auto& [optionKey, optionValue] : options.getOptions()) {
                        requestStream << std::setw(prefixLength) << ""
                                      << ":" << std::setw(keyLength) << ""
                                      << " : " << optionKey << "=" << optionValue << "\n";
                    }
                    prefix = "";
                }
            }

            if (!body.empty()) {
                prefix = "Body";
                requestStream << std::setw(prefixLength) << prefix << ":\n"
                              << utils::hexDump(body.data(), body.size(), 0, false, palette) << "\n";
            }

            std::string string = std::move(requestStream).str();
            if (!string.empty()) {
                string.pop_back();
            }

            return string;
        }
    } // namespace

    std::string toString(const std::string& method,
                         const std::string& url,
                         const std::string& version,
                         const std::map<std::string, std::string>& queries,
                         const web::http::CiStringMap<std::string>& header,
                         const web::http::CiStringMap<std::string>& trailer,
                         const web::http::CiStringMap<std::string>& cookies,
                         const std::vector<char>& body) {
        return renderRequest(method, url, version, queries, header, trailer, cookies, body, utils::plainHexDumpPalette);
    }

    MessagePresentation toStringPresentation(const std::string& method,
                                             const std::string& url,
                                             const std::string& version,
                                             const std::map<std::string, std::string>& queries,
                                             const web::http::CiStringMap<std::string>& header,
                                             const web::http::CiStringMap<std::string>& trailer,
                                             const web::http::CiStringMap<std::string>& cookies,
                                             const std::vector<char>& body) {
        return {renderRequest(method, url, version, queries, header, trailer, cookies, body, utils::plainHexDumpPalette),
                renderRequest(method, url, version, queries, header, trailer, cookies, body, utils::terminalHexDumpPalette)};
    }

    std::string toString(const std::string& version,
                         const std::string& statusCode,
                         const std::string& reason,
                         const web::http::CiStringMap<std::string>& header,
                         const web::http::CiStringMap<web::http::CookieOptions>& cookies,
                         const std::vector<char>& body) {
        return renderResponse(version, statusCode, reason, header, cookies, body, utils::plainHexDumpPalette);
    }

    MessagePresentation toStringPresentation(const std::string& version,
                                             const std::string& statusCode,
                                             const std::string& reason,
                                             const web::http::CiStringMap<std::string>& header,
                                             const web::http::CiStringMap<web::http::CookieOptions>& cookies,
                                             const std::vector<char>& body) {
        return {renderResponse(version, statusCode, reason, header, cookies, body, utils::plainHexDumpPalette),
                renderResponse(version, statusCode, reason, header, cookies, body, utils::terminalHexDumpPalette)};
    }

} // namespace httputils
