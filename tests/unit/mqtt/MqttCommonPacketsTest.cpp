// SPDX-License-Identifier: LGPL-3.0-or-later OR MIT
#include "iot/mqtt/packets/Connack.h"
#include "iot/mqtt/packets/Connect.h"
#include "iot/mqtt/packets/Disconnect.h"
#include "iot/mqtt/packets/Pingreq.h"
#include "iot/mqtt/packets/Pingresp.h"
#include "iot/mqtt/packets/Suback.h"
#include "iot/mqtt/packets/Subscribe.h"
#include "iot/mqtt/packets/Unsuback.h"
#include "iot/mqtt/packets/Unsubscribe.h"
#include "tests/support/TestResult.h"

#include <list>
#include <string>
#include <vector>

int main() {
    using namespace iot::mqtt::packets;
    tests::support::TestResult result;
    const Connect connect("sender", 0, true, "", "", 0, false, "", "", false);
    result.expectTrue(connect.getClientId() == "sender" && connect.getConnectFlags() == 0x02 && connect.getCleanSession(),
                      "common CONNECT");
    result.expectTrue(Connack(0, 0).serialize() == std::vector<char>{0x20, 2, 0, 0}, "common CONNACK");
    result.expectTrue(Subscribe(1, {{"a", 1}}).getPacketIdentifier() == Suback(1, {1}).getPacketIdentifier(), "subscription ids");
    result.expectTrue(Unsubscribe(2, {"a"}).getPacketIdentifier() == Unsuback(2).getPacketIdentifier(), "unsubscription ids");
    result.expectTrue(Pingreq().serialize() == std::vector<char>{char(0xc0), 0}, "common PINGREQ");
    result.expectTrue(Pingresp().serialize() == std::vector<char>{char(0xd0), 0}, "common PINGRESP");
    result.expectTrue(Disconnect().serialize() == std::vector<char>{char(0xe0), 0}, "common DISCONNECT");
    return result.processResult();
}
