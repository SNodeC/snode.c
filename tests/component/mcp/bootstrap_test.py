# SNode.C - A Slim Toolkit for Network Communication
# Copyright (C) Volker Christian <me@vchrist.at>
#               2020, 2021, 2022, 2023, 2024, 2025, 2026
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU Lesser General Public License as published
# by the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public License
# along with this program. If not, see <http://www.gnu.org/licenses/>.
#
# ---------------------------------------------------------------------------
#
# MIT License
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

import errno
import json
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import time
import tty

from stdio_test import Client, request


def check_pty_response(command, env, wire, ready):
    master, slave = pty.openpty()
    tty.setraw(slave)
    child = subprocess.Popen(command, stdin=slave, stdout=slave, stderr=slave, env=env)
    os.close(slave)
    try:
        data = b""
        until = time.monotonic() + 5
        sent = False
        complete = False
        while not complete and child.poll() is None and time.monotonic() < until:
            if select.select([master], [], [], 0.1)[0]:
                try:
                    data += os.read(master, 65536)
                except OSError as error:
                    if error.errno != errno.EIO:
                        raise
                if not sent and ready in data:
                    os.write(master, wire)
                    sent = True
                complete = sent and any(
                    line.startswith(b"{") and line.endswith(b"}") for line in data.splitlines()
                )
        assert complete, (child.poll(), data)
        responses = [json.loads(line) for line in data.splitlines() if line.startswith(b"{")]
        assert any(reply.get("jsonrpc") == "2.0" and reply.get("id") == 1 and "result" in reply
                   for reply in responses), data
        child.send_signal(signal.SIGTERM)
        assert child.wait(timeout=5) == 241
    finally:
        os.close(master)
        if child.poll() is None:
            child.kill()
            child.wait()


def run(fixture, demo, headers, showcase, dev_http, showcase_http, client):
    with tempfile.TemporaryDirectory(prefix="mcp-bootstrap-") as directory:
        env = dict(os.environ, XDG_CONFIG_HOME=directory, XDG_STATE_HOME=directory)
        wire = json.dumps(request("server/discover", 1)).encode() + b"\n"
        demo_args = ["mcp", "--header-root", headers]
        for executable in (demo, showcase):
            command = [executable, "--config-file", "/dev/null"]
            for option, marker in [("--help", b"Usage:"), ("--version", b"."), ("--show-config", b"log-console")]:
                result = subprocess.run(command + [option], input=b"", capture_output=True, env=env, timeout=5)
                assert result.returncode == 2 and not result.stdout and marker in result.stderr, (option, result)
                assert b"stdio ready" not in result.stderr, (option, result)
        # Rejected, configuration-only and disabled invocations never open application resources.
        linked_headers = Path(directory) / "linked-headers"
        linked_headers.symlink_to(headers, target_is_directory=True)
        for executable, instance in [(demo, "mcp-stdio"), (showcase, "mcp-stdio"),
                                     (dev_http, "mcp-http"), (showcase_http, "mcp-http")]:
            command = [executable, "--config-file", "/dev/null", "--quiet"]
            registration = ["mcp", "--header-root", str(linked_headers)]
            written = Path(directory) / (Path(executable).name + ".conf")
            for flags, expected in [(["--bogus"], 2), (["--show-config"], 2),
                                    (["--write-config", str(written)], 2), (["--disabled=true"], 0), ([], 1)]:
                args = [instance] + flags + registration if instance == "mcp-http" else registration + [instance] + flags
                result = subprocess.run(command + args, input=b"", capture_output=True, env=env, timeout=5)
                assert result.returncode == expected, (executable, flags, result)
            assert written.is_file(), (executable, written)

        # Certificate options enable the TLS default, but an explicitly disabled listener opens no registry.
        disabled_tls = [showcase_http, "--config-file", "/dev/null", "mcp-http", "--disabled=true",
                        "mcp-https", "--disabled=true", "tls", "--cert", __file__, "--cert-key", __file__,
                        "mcp", "--header-root", str(linked_headers)]
        result = subprocess.run(disabled_tls, input=b"", capture_output=True, env=env, timeout=5)
        assert result.returncode == 0, result

        for transport, selection in [("stdio", ["--server", "/missing"]), ("http", ["--transport", "http"]),
                                     ("https", ["--transport", "https"])]:
            command = [client, "--config-file", "/dev/null", "client"] + selection + ["mcp-client-" + transport]
            for flags, expected in [(["--show-config"], 2), (["--disabled=true"], 0)]:
                result = subprocess.run(command + flags, capture_output=True, env=env, timeout=5)
                assert result.returncode == expected, (transport, flags, result)
        for executable, args in [(fixture, []), (demo, demo_args), (showcase, demo_args)]:
            command = [executable, "--config-file", "/dev/null"]
            refused = subprocess.run(command + ["--daemonize=true"] + args, input=wire, capture_output=True, env=env, timeout=5)
            assert refused.returncode == 1 and refused.stdout == b"" and refused.stderr == b"", refused
            initialize = json.dumps(request("initialize", 1, {
                "protocolVersion": "2025-11-25", "capabilities": {},
                "clientInfo": {"name": "shared-console-test", "version": "1"}
            }, modern=False)).encode() + b"\n"
            logfile = Path(directory) / (Path(executable).name + ".log")
            for flags in [[], ["--quiet=false", "--log-console", "stdout"]]:
                shared = subprocess.run(command + ["--enforce-log-file", "--log-file", str(logfile)] + flags + args,
                                        input=initialize, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=5)
                assert shared.returncode == 0, shared
                messages = [json.loads(line) for line in shared.stdout.splitlines()]
                assert len(messages) == 1 and messages[0]["jsonrpc"] == "2.0" and messages[0]["id"] == 1, messages
                assert messages[0]["result"]["protocolVersion"] == "2025-11-25", messages
                assert ("fixture ready" if executable == fixture else "stdio ready") in logfile.read_text()
            with open(os.devnull, "wb") as sink:
                discarded = subprocess.run(command + args, input=initialize, stdout=sink, stderr=sink, env=env, timeout=5)
                assert discarded.returncode == 1, discarded
        quiet = subprocess.run([demo, "--config-file", "/dev/null", "--quiet"] + demo_args,
                               input=wire, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=5)
        assert quiet.returncode == 0 and json.loads(quiet.stdout)["id"] == 1, quiet
        retained = Client(fixture, ["--config-file", "/dev/null"], directory)
        retained.send(request("server/discover", 2))
        assert retained.receive()["id"] == 2
        diagnostics = retained.finish()
        assert b"fixture direct stdout diagnostic" in diagnostics and b"MCP fixture ready" in diagnostics, diagnostics
        shown = subprocess.run([fixture, "--config-file", "/dev/null", "--show-config"], input=b"", capture_output=True, env=env, timeout=5)
        assert shown.stdout == b"" and shown.stderr, shown
        path = Path(directory) / "daemon.conf"
        path.write_text("daemonize=false\n")
        reparsed = subprocess.run([fixture, "--config-file", str(path), "mcp", "--fixture-reparse-config", str(path)],
                                 input=wire, capture_output=True, env=env, timeout=5)
        assert reparsed.returncode == 2 and reparsed.stdout == b"", reparsed
        assert b"daemonize" in reparsed.stderr and b"AddressSanitizer" not in reparsed.stderr, reparsed.stderr
        check_pty_response([demo, "--config-file", "/dev/null"] + demo_args, env, wire, b"stdio ready")
        check_pty_response([fixture, "--config-file", "/dev/null"],
                           dict(env, SNODEC_TEST_STDIO_WRITE_EAGAIN="1"), wire, b"MCP fixture ready")
        print("PASS: stdout retention, silent daemon refusal, bootstrap reparse cleanup, shared console pipes and non-quiet tty")


if __name__ == "__main__":
    run(*sys.argv[1:])
