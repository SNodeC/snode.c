"""Trace stdio shutdown under strace, or check an existing capture directory."""

import argparse
import collections
import errno
import itertools
import os
import re
import shlex
import signal
import subprocess
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("directory", type=Path, help="directory for the logs and traces")
parser.add_argument("--fixture", type=Path, help="run StdioShutdownQualification to generate fresh traces")
options = parser.parse_args()
output = options.directory.resolve()

cases = {
    "probe": (0, None),
    "collect": (1, "wait4:retval=0:when=2..5"),
    "withheld": (1, "wait4:retval=0:when=2..100"),
    "grace": (1, "kill:retval=0:when=1"),
    "late": (1, "kill:retval=0:when=1"),
    "ten": (10, "kill:retval=0:when=1..10"),
    "hundred": (100, "kill:retval=0:when=1..100"),
    "enospc": (1, "pidfd_send_signal:retval=0:when=1"),
    "supervised": (2, None),
    "release": (2, "pidfd_send_signal:retval=0:when=3..4"),
    "final": (2, "pidfd_send_signal:retval=0:when=3..4"),
}

if options.fixture:
    fixture = options.fixture.resolve()
    output.mkdir(parents=True, exist_ok=True)
    syscalls = ("wait4,waitid,pidfd_open,kill,pidfd_send_signal,nanosleep,clock_nanosleep,"
                "poll,ppoll,epoll_wait,epoll_pwait,epoll_pwait2,epoll_ctl,timerfd_settime,write")
    failed = []
    for case, (count, inject) in cases.items():
        args = ["strace", "-qq", "-r", "-ttt", "-T", "-s", "160", "-o", str(output / (case + ".trace")), "-e", "trace=" + syscalls]
        if inject:
            args.extend(["-e", "inject=" + inject])
        args.extend([str(fixture), case, str(count)])
        config = output / case
        config.mkdir(mode=0o700, exist_ok=True)
        env = dict(os.environ, XDG_CONFIG_HOME=str(config), XDG_STATE_HOME=str(config), XDG_RUNTIME_DIR=str(config), TMPDIR=str(config))
        with (output / (case + ".log")).open("w") as log:
            print(shlex.join(args), file=log, flush=True)
            try:
                status = subprocess.run(args, cwd=output, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=25).returncode
            except subprocess.TimeoutExpired:
                status = 124
            print("exit", status, file=log)
            print(case, status, flush=True)
            if status:
                failed.append(case)
    if failed:
        sys.exit("Failed to capture " + ", ".join(failed))

totals = collections.Counter()
failures = []
print("durations in ms from CLOCK_MONOTONIC, epoll columns count outer waits during shutdown")
print("case        N   toFirst  firstExp  pulses  toReturn  wait4 sleeps zero positive reaped  liveAtReturn timeout cleanup")
for case, (n, _) in cases.items():
    log = (output / (case + ".log")).read_text()
    trace = (output / (case + ".trace")).read_text()
    assert log.endswith("exit 0\n"), case
    events = collections.defaultdict(list)
    for line in log.splitlines():
        if line.startswith("F13 "):
            _, ns, tick, stopping, event, a, b = line.split()
            events[event].append((int(ns), int(tick), int(stopping), int(a), int(b)))
    if case == "probe":
        assert [x[4] for x in events["probe-entry"]] == [0] * 4
        assert [x[4] for x in events["probe-queued"]] == [1] * 3
        assert all(x[2] for x in events["probe-entry"])
        between = trace.split(" probe-entry 0 0", 1)[1].split(" probe-entry 3 0", 1)[0]
        assert len(re.findall(r"epoll_pwait\(\d+, \[\], 3, 0, \[\], 8\)", between)) == 3
        print("probe      3 requeues with no other resource, each sets pending and causes a zero timeout")
    else:
        status = events["status"]
        pids = {x[3] for x in status}
        assert len(pids) == len(status) == n and min(pids) > 0
        for label in ("record", "establishment", "linked", "returned-child", "terminated",
                      "flow-end", "deliveries", "exit-observed", "before-cleanup"):
            assert collections.Counter(x[3] for x in events[label]) == collections.Counter(pids), (case, label)
        assert not events["callback"] and all(x[4] == 0 for x in events["linked"] + events["deliveries"])
        assert all(x[4] == 1 for x in events["flow-end"])
        assert sorted(x[3:] for x in events["record"]) == sorted(x[3:] for x in events["terminated"])
        assert all(x[2] for x in events["terminated"] + events["pulse"] + events["first-dispatch"])
        assert events["returned"][0][3] == 0
        assert events["before-cleanup"][0][0] - events["parent-alive"][0][0] >= 100000000
        supervised = case in ("supervised", "release", "final")
        expected = 0 if supervised else errno.ENOSPC if case == "enospc" else errno.EMFILE
        assert all(x[4] == expected for x in events["establishment"])
        assert all((x[4] >= 0) == (expected != errno.EMFILE) for x in status)
        if expected == errno.EMFILE:
            assert len(re.findall(r"pidfd_open\(\d+, 0\) = -1 EMFILE", trace)) == n
        if expected == errno.ENOSPC:
            assert re.search(r"epoll_ctl\(.+EPOLL_CTL_ADD.+ = -1 ENOSPC", trace)
        if supervised:
            assert len(re.findall(r"pidfd_send_signal\(\d+, SIGTERM, NULL, 0\) = 0", trace)) == n
        else:
            assert events["shutdown"][0][3] == 0 and events["first-dispatch"][0][3] == 1
        if case != "supervised":
            kills = re.findall(r"(?:pidfd_send_signal|kill)\(\d+, SIGKILL.*? = 0( \(INJECTED\))?", trace)
            assert len(kills) == n and all(bool(k) == (case not in ("collect", "withheld")) for k in kills)
        if case in ("collect", "withheld"):
            assert "wait4(" in trace and "(INJECTED)" in trace
        waits = re.findall(r"wait4\((\d+), .*?, WNOHANG, NULL\)\s+= (\d+)", trace)
        assert len(waits) == trace.count("wait4(") and waits
        assert all(int(pid) in pids and int(result) in (0, int(pid)) for pid, result in waits)
        reaped = [int(pid) for pid, result in waits if pid == result]
        cleaned = [x[3] for x in events["cleanup"]]
        assert collections.Counter(reaped + cleaned) == collections.Counter(pids)
        assert all(x[4] == (signal.SIGKILL if case == "withheld" else 37) for x in events["cleanup"])
        records = {x[3]: x[4] for x in events["record"]}
        assert all(records[pid] == -errno.ETIMEDOUT for pid in cleaned)
        assert all(records[pid] == (signal.SIGKILL if case in ("collect", "withheld") else 37 << 8) for pid in reaped)
        assert all(x[4] == (x[3] if x[3] in cleaned else -errno.ECHILD) for x in events["exit-observed"] + events["before-cleanup"])
        assert re.search(r"waitid\(P_ALL, .*? = -1 ECHILD", trace)
        active = trace.split(" shutdown ", 1)[1].split(" returned ", 1)[0]
        sleeps = active.count("nanosleep(")
        assert sleeps == trace.count("nanosleep(") == active.count("tv_nsec=1000000}")
        attempts = re.findall(r"(wait4|clock_nanosleep|nanosleep)\(", active)
        assert all(0 < i < len(attempts) - 1 and attempts[i - 1] == "wait4" and attempts[i + 1] == "wait4"
                   for i, item in enumerate(attempts) if item != "wait4")
        timeouts = [int(x) for x in re.findall(r"epoll_pwait\(.+?, 3, (-?\d+), (?:\[\]|0x[0-9a-f]+), 8\)", active)]
        assert len(timeouts) == active.count("epoll_pwait(")
        longest = max((len(list(group)) for zero, group in itertools.groupby(t == 0 for t in timeouts) if zero), default=0)
        live = sum(x[4] == 0 for x in events["returned-child"])
        unavailable = sum(s == -errno.ETIMEDOUT for s in records.values())
        first = (events["first-dispatch"][0][0] - events["shutdown"][0][0]) / 1e6
        duration = (events["returned"][0][0] - events["shutdown"][0][0]) / 1e6
        pulses = events["pulse"]
        exp = pulses[0][4] if pulses else 0
        print(f"{case:10} {n:3} {first:9.3f} {exp:8} {len(pulses):7} {duration:9.3f} {len(waits):6} {sleeps:6} "
              f"{timeouts.count(0):4} {sum(t > 0 for t in timeouts):8} {len(reaped):6} {live:13} {unavailable:7} {len(cleaned):7}")
        if case == "release":
            print("  first to second dispatch %.3f ms" % ((events["second-dispatch"][0][0] - events["first-dispatch"][0][0]) / 1e6))
        if case == "final":
            print("  clock released to return %.3f ms (includes remaining teardown)" % ((events["returned"][0][0] - events["clock-released"][0][0]) / 1e6))
        if len(pulses) >= 6:
            print("  sixth pulse (0 live, positive waitable, -10 ECHILD)", dict(collections.Counter("waitable" if x[4] > 0 else x[4] for x in events["in-dispatch"])))
        totals.update(children=n, waits=len(waits), sleeps=sleeps, reaped=len(reaped), live=live,
                      unavailable=unavailable, cleaned=len(cleaned), terminations=len(events["terminated"]), callbacks=len(events["callback"]))
        if sleeps:
            failures.append(f"{case}: {sleeps} synchronous sleeps " + ("inside terminate" if case == "final" else "while dispatch still possible"))
        if cleaned:
            failures.append(f"{case}: {len(cleaned)} uncollected children required test cleanup")
        # Only release queues a second independent next-tick marker.
        if longest > (2 if case == "release" else 1):
            failures.append(f"{case}: {longest} consecutive zero-timeout outer waits")
print("totals", dict(totals))
for failure in failures:
    print("FAIL", failure)
print("F13", "OPEN" if failures else "PASS")
sys.exit(bool(failures))
