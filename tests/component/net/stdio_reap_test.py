"""Check the launcher's own waits and signals, excluding the child's syscalls."""

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

strace, fixture, mode = sys.argv[1:]
with tempfile.TemporaryDirectory() as work:
    trace = Path(work) / "parent"
    args = [strace, "-qq", "-ttt", "-o", str(trace),
            "-e", "trace=wait4,pidfd_open,epoll_ctl,kill,pidfd_send_signal"]
    if mode == "observer-failure":
        # Keep the child unavailable through the exponential ramp and two capped polls.
        args += ["-e", "inject=wait4:retval=0:when=1..9"]

    # LeakSanitizer cannot attach under ptrace. The ordinary fixture runs with leak checks.
    env = dict(os.environ, LSAN_OPTIONS="detect_leaks=0")
    result = subprocess.run([*args, fixture, mode], env=env, stderr=subprocess.PIPE, text=True)
    if result.returncode == 77 or ("ptrace" in result.stderr.lower() and "Operation not permitted" in result.stderr):
        print(result.stderr)
        sys.exit(77)
    calls = trace.read_text()
    print(calls)
    assert result.returncode == 0, result.stderr

waits = [line for line in calls.splitlines() if "wait4(" in line]
assert waits and all(", WNOHANG," in line for line in waits), waits
children = re.findall(r"pidfd_open\((\d+),", calls)
collected = re.findall(r"wait4\((\d+), .*\)\s+= \1$", calls, re.MULTILINE)
assert sorted(collected) == sorted(children) and children, (collected, children)

signals = re.findall(r"(?:pidfd_send_signal|kill)\(\d+, (SIG\w+)", calls)
if mode.startswith("observer-"):
    assert "EMFILE" in calls and f"kill({children[0]}, SIGKILL)" in calls
elif mode == "enable-failure":
    assert "ENOSPC" in calls and "pidfd_send_signal(" in calls
elif mode == "escalation":
    assert signals == ["SIGTERM", "SIGKILL"], signals
elif mode == "reply-after-eof":
    assert not signals, signals
elif mode == "destroy":
    assert signals == ["SIGKILL"], signals

if mode == "observer-failure":
    assert calls.count("(INJECTED)") == 9
    times = [float(line.split()[0]) for line in waits]
    # The initial ownership check precedes kill. Use lower bounds to tolerate slow hosts.
    for index, delay in enumerate((1, 2, 4, 8, 16, 32, 64, 64, 64)):
        assert (times[index + 1] - times[index]) * 1000 >= delay - 0.6, times
