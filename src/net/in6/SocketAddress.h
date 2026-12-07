// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
#pragma once
#include "net/InternetAddress.h"

namespace net::in6 {
    using SocketAddress = net::InternetAddress<sockaddr_in6>;
}
