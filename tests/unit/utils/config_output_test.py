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
import os
from pathlib import Path
import pty
import re
import shlex
import subprocess
import sys
import tempfile
import tty


def terminal_output(command, env, *, diagnostic=False):
    master, slave = pty.openpty()
    tty.setraw(slave)
    try:
        result = subprocess.run(command, env=env, timeout=5,
                                stdout=subprocess.PIPE if diagnostic else slave,
                                stderr=slave if diagnostic else subprocess.PIPE)
        assert result.returncode == 2 and not (result.stdout if diagnostic else result.stderr), result
        os.close(slave)
        slave = -1
        data = b""
        ended = False
        while not ended:
            try:
                chunk = os.read(master, 65536)
                data += chunk
                ended = not chunk
            except OSError as error:
                assert error.errno == errno.EIO, error
                ended = True
    finally:
        if slave >= 0:
            os.close(slave)
        os.close(master)

    return data


def run(executable, project_version):
    with tempfile.TemporaryDirectory(prefix="config-output-") as directory:
        env = dict(os.environ, LC_ALL="C", XDG_CONFIG_HOME=directory, XDG_STATE_HOME=directory, XDG_RUNTIME_DIR=directory)
        command = [executable, "--config-file", "/dev/null"]
        missing_path = ["-w", directory + "/absent/x.conf"]
        missing_error = b"Writing config file: " + os.fsencode(os.strerror(errno.ENOENT))
        cases = [
            ("help", ["--help"], True, b"Usage:"),
            ("version", ["--version"], True, project_version.encode("ascii")),
            ("config", ["-s"], True, b"log-console"),
            ("command", ["--command-line"], True, os.fsencode(Path(executable).name)),
            ("write", ["-w", directory + "/success.conf"], True, b"SUCCESS"),
            ("write-error", missing_path, False, missing_error),
            ("write-validation", ["-w", directory], False, b"Error"),
            ("invalid", ["--bogus"], False, b"bogus"),
            ("invalid-version-off", ["--version=false", "--bogus"], False, b"bogus"),
            ("unknown", ["unknown-command"], False, b"unknown-command"),
        ]
        for name, arguments, normal, marker in cases:
            result = subprocess.run(command + arguments, capture_output=True, env=env, timeout=5)
            # Initial validation exits 1; the existing CLI-only paths exit 2, including success.
            assert result.returncode == (1 if name == "write-validation" else 2), (name, result)
            selected = result.stdout if normal else result.stderr
            other = result.stderr if normal else result.stdout
            assert marker in selected and not other, (name, result)
            if name == "command":
                template = result.stdout.decode().split("\n\n", 1)[1]
                assert shlex.split(template) == [executable], result
            if name == "version":
                assert result.stdout == marker + b"\n\n", result
                foreground = subprocess.run(command + ["--daemonize", "--version"], capture_output=True, env=env, timeout=5)
                assert foreground.returncode == 2 and foreground.stdout == result.stdout and not foreground.stderr, foreground
                assert not list(Path(directory, "snode.c").glob("*.pid")), foreground
            if not normal:
                assert b"\x1b" not in selected, (name, result)
        config = subprocess.run(command + ["--version=false", "--show-config", "--bogus"], capture_output=True, env=env, timeout=5)
        assert config.returncode == 2 and b"log-console" in config.stdout and b"bogus" in config.stderr, config
        unwritten = Path(directory, "parse-error.conf")
        invalid = subprocess.run(command + ["--write-config", str(unwritten), "--bogus"],
                                 capture_output=True, env=env, timeout=5)
        assert invalid.returncode == 2 and b"bogus" in invalid.stderr and not unwritten.exists(), invalid
        stderr_path = Path(directory, "stderr.txt")
        with stderr_path.open("wb") as stderr:
            failed_write = subprocess.run(command + missing_path, stdout=subprocess.PIPE, stderr=stderr, env=env, timeout=5)
        diagnostic = stderr_path.read_bytes()
        assert failed_write.returncode == 2 and not failed_write.stdout, failed_write
        assert missing_error in diagnostic and b"\x1b" not in diagnostic, diagnostic
        assert Path(directory, "success.conf").read_text(), "configuration file was not written"
        forced = subprocess.run(command + ["--monochrom=false", "--log-console", "stdout", "--bogus"],
                                capture_output=True, env=env, timeout=5)
        assert forced.returncode == 2 and not forced.stdout and b"bogus" in forced.stderr, forced
        assert b"\x1b" not in forced.stderr, forced
        diagnostic = terminal_output(command + ["--monochrom=false", "--bogus"], env, diagnostic=True)
        assert b"\x1b[31m" in diagnostic, diagnostic

        scoped = ["--log-level", "6", "mcp-http", "local", "--port", "8088"]
        for arguments in (scoped + ["--command-line"],
                          ["--command-line=required", "mcp-http", "--disabled=true"],
                          scoped + ["--command-line=active"],
                          ["--monochrom=false", *scoped, "--command-line=complete"]):
            plain = subprocess.run(command + arguments, capture_output=True, env=env, timeout=5)
            assert plain.returncode == 2 and not plain.stderr and b"\x1b" not in plain.stdout, plain
            colored = terminal_output(command + arguments, env)
            assert re.sub(rb"\x1b\[[0-9;]+m", b"", colored) == plain.stdout, (colored, plain)
            legend, template = colored.split(b"\n\n", 1)
            assert b"\x1b[1;31m<REQUIRED>\x1b[0m" in legend, legend
            program = re.match(rb"\x1b\[1;32m([^\x1b\n]+)\x1b\[0m ", template)
            assert program and shlex.split(os.fsdecode(program[1])) == [executable], template
            assert b"    \x1b[1;36mmcp-http\x1b[0m" in template, template
            assert b" \x1b[2;90m\\\n" in template, template
            if "--command-line=required" in arguments:
                assert b"\x1b[32m--disabled\x1b[0m=true" in template, template
            else:
                assert b"        \x1b[1;36mlocal\x1b[0m" in template, template
                assert b"            \x1b[32m--port\x1b[0m 8088" in template, template
            if "--command-line=complete" in arguments:
                assert b"\x1b[33m<OMIT>\x1b[0m" in legend, legend

        monochrome = terminal_output(command + ["--monochrom", *scoped, "--command-line"], env)
        assert b"\x1b" not in monochrome and b"--port 8088" in monochrome, monochrome
        print("PASS: requested stdout, diagnostic stderr, unchanged exits, stream-specific color and write-config outcomes")


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2])
