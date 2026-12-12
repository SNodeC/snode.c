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

#pragma once
#include "mcp/Protocol.h"
#include "mcp/Results.h"

namespace mcp::detail {
    const char* extensionField(ProtocolEra era);
    const Json* extensionSettings(ProtocolEra era, const Json& capabilities, const std::string& identifier);
    void addExtension(std::vector<Extension>& contracts, Extension contract);
    bool supports(const Extension& contract, const Json& client);
    bool permits(const std::vector<Extension>& contracts,
                 ProtocolEra era,
                 const Json& client,
                 const std::string& method,
                 const Json* server = nullptr);
    bool validProgress(const Progress& progress, const std::optional<double>& previous = {});
    bool validProgressToken(const Json& token);
    Progress decodeProgress(const Json& params);
    Json encodeProgress(const Progress& progress, Json token);
    Json implementation(const Implementation& description);
    ResourceContents decodeResource(const Json& value);
    Content decodeContent(const Json& value);
    ResourceResult decodeResourceResult(const Json& value);
    PromptResult decodePromptResult(const Json& value);
    CompletionResult decodeCompletionResult(const Json& value);
    Json encode(const Annotations& annotations);
    Json encode(const ResourceContents& contents);
    Json encode(const Content& content);
    void metadata(Json& value, const Json& meta);
    void display(Json& value, const std::optional<std::string>& title, const std::vector<Icon>& icons);
} // namespace mcp::detail
