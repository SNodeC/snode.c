# F13 stdio launcher shutdown qualification

**Open at `d193b3617`.** Every launcher wait used `WNOHANG`. The launcher still slept on the dispatch thread and lost ownership of children whose status was unavailable at the deadline.

## Reproduce

Use a native Linux GCC build configured with `SNODEC_BUILD_TESTS=ON` and the epoll multiplexer. The host must allow seccomp and tracing a child process. The recorded run used GCC 16.2.0 and strace 7.3. Set `build` to the absolute path of the configured build directory and run from the source root.

```sh
cmake --build "$build" --target StdioShutdownQualification
python3 -B tests/component/net/stdio-shutdown/qualify.py "$build/f13" \
    --fixture "$build/tests/component/net/StdioShutdownQualification"
```

Omit `--fixture` and its argument to check an existing capture directory. A fresh capture writes one log and syscall trace per process. Each log starts with the exact command. A zero fixture status means the measurement and cleanup finished. The checker exits with status 1 and reports `F13 OPEN` for the defects below. The diagnostic is opt-in and excluded from the default build and CTest suite.

[ShutdownQualification.cpp](ShutdownQualification.cpp) reuses the [stdio launcher fixture](../StdioLaunchTest.cpp), including its seccomp failures and two-child shutdown trigger. Only the diagnostic target uses GCC's `-fno-access-control` to inspect the PID, pidfd, flow link and stored result. [qualify.py](qualify.py) traces the launching thread. Each F13 marker records monotonic nanoseconds, tick number, STOPPING flag, event and two event-specific values. A separate timerfd generates 20 ms pulses during graceful shutdown.

## Measurements at d193b3617

| Scenario | What the test controls | Observed result |
| --- | --- | --- |
| probe | Three finite next-tick requeues with no other resource | Each set pending and caused a zero-timeout outer wait |
| collect | Real SIGKILL, four empty wait results after the initial probe | Four sleeps, then one real collection |
| withheld | Real SIGKILL, wait results withheld beyond 64 ms | Timeout, independent waitid found SIGKILL status |
| grace | Orphan exits at the second graceful pulse | Already timed out, waitable by pulse six |
| late | One orphan held alive past framework return | 65.671 ms to first dispatch, 101 subsequent clock callbacks |
| ten | Ten simultaneous orphans | 650.003 ms to first dispatch |
| hundred | 100 simultaneous orphans | 6478.165 ms to first dispatch |
| enospc | Valid pidfd with failed epoll registration | 65.152 ms to first dispatch |
| supervised | Two watched children ignore TERM and exit at pulse two | Both reaped during grace with exit code 37, no sleeps |
| release | Two watches released in a graceful tick | 130.295 ms between consecutive dispatch markers |
| final | Two watches retained through grace | 134.682 ms from clock release inside terminate to return, including remaining teardown |

All 6463 wait4 calls carried WNOHANG. The traces also contained 6123 synchronous sleeps while more dispatch was possible and 105 inside terminate. The outer epoll_pwait timeout determines whether a tick blocks. Inner epoll_wait calls with zero timeout drain an already ready set.

The observer failure cases use EMFILE from pidfd_open, except for ENOSPC from epoll_ctl. In the gated cases strace suppresses the selected SIGKILL calls and real children wait for pipe EOF. The two real SIGKILL controls instead inject empty wait4 results. These cases test delayed reapability without reproducing uninterruptible kernel sleep. The measured intervals include tracing and scheduling overhead.

## Findings

**High severity — synchronous dispatch stalls.** In `src/core/EventLoop.cpp:395–417`, STOPPING precedes multiplexer shutdown. Timer removal destroys the callback holding the launcher. Its deleter calls `Launcher::release` in `src/core/socket/stream/stdio/Launcher.cpp:255–272`, entering a 64 ms loop with 1 ms sleeps per child before the two-second graceful budget starts. Releasing observers during a tick can stall dispatch in the same way. The programmed delay scales as 64 ms times the number of overdue children, plus overshoot. The last possible tick is at line 412. After the loop exits, terminate disables observers and clearEventQueue destroys queued receivers. The first permitted final-reap point is after line 421 returns.

Timers enabled during STOPPING are deleted immediately by `TimerEventReceiver.cpp:98–105`. Repeatedly scheduling the next tick would keep the loop busy. Existing watches can collect during grace. Once an observer has been released, `DescriptorEventPublisher.cpp:168–196` has already removed its watch. A new registration may fail even with a valid pidfd.

**High severity — lost reaping owner.** The launcher holds the wait obligation from spawn. The flow's child link is non-owning. At `Launcher.cpp:228–244` a final zero wait result stores ETIMEDOUT, clears the PID and flow link, and lets the completion barrier open. The launcher deletes itself. The application can survive the return from start or free with no remaining collector.

All 121 children had one establishment report and one flow termination. The stored result at termination matched the result after return. STOPPING suppressed completion callbacks. Three children were collected by the launcher. The other 118 had timeout records, including 116 still alive at return. After exit, two non-consuming waitid observations separated by at least 100 ms found the uncollected children. The test consumed their statuses and verified ECHILD per PID and for P_ALL.

A bounded teardown can return before a child exits. If the application continues without another framework call, the existing loop cannot service a later wait. Closure requires an explicit transfer to an accepting host, an approved collector that outlives the loop, or a contract requiring actual process exit and reparenting. The last option gives up the surviving-host guarantee.
