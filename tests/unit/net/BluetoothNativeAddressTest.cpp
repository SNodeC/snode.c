// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#include "net/l2/SocketAddress.h"
#include "net/rc/SocketAddress.h"
#include "support/TestResult.h"

#include <bluetooth/bluetooth.h>
#include <bluetooth/l2cap.h>
#include <bluetooth/rfcomm.h>
#include <string>

int main() {
    tests::support::TestResult result;
    const bdaddr_t fullAddress{{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

    sockaddr_l2 l2{};
    l2.l2_family = AF_BLUETOOTH;
    l2.l2_bdaddr = fullAddress;
    l2.l2_psm = htobs(25);
    result.expectTrue(net::l2::SocketAddress(l2, sizeof(l2)).toString() == "FF:FF:FF:FF:FF:FF:25", "full L2CAP address and PSM");

    sockaddr_rc rc{};
    rc.rc_family = AF_BLUETOOTH;
    rc.rc_bdaddr = fullAddress;
    rc.rc_channel = 3;
    result.expectTrue(net::rc::SocketAddress(rc, sizeof(rc)).toString() == "FF:FF:FF:FF:FF:FF:3", "full RFCOMM address and channel");

    return result.processResult();
}
