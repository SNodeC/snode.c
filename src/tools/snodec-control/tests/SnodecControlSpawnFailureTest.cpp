// SPDX-FileCopyrightText: 2020-2026 Volker Christian <me@vchrist.at>
// SPDX-License-Identifier: MIT OR LGPL-3.0-or-later

#include "ProcessRunner.h"
#include "TestResult.h"

#include <string>
#include <vector>

int main() {
    snodec::control::test::TestResult testResult;

    // Native glibc reports the missing executable directly. QEMU user mode can report child exit 127 instead.
    const auto result = snodec::control::runProcessAttachedAsForegroundJob("/does/not/exist/snodec-control-fake", {});
    testResult.expectTrue(!result.spawned, "spawn failure: a nonexistent executable is never reported as spawned");
    testResult.expectTrue(!result.spawnError.empty(), "spawn failure: a descriptive spawn error is set");

    return testResult.processResult();
}
