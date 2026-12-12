// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#ifndef IOT_MQTT_DETAIL_MESSAGEJSON_H
#define IOT_MQTT_DETAIL_MESSAGEJSON_H

#include <nlohmann/json_fwd.hpp>
#include <string>

namespace iot::mqtt::detail {
    nlohmann::json messageJson(const std::string& payload);
    std::string readMessage(const nlohmann::json& message);
} // namespace iot::mqtt::detail

#endif // IOT_MQTT_DETAIL_MESSAGEJSON_H
