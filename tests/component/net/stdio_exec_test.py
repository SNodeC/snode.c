from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile


endpoint = Path(sys.argv[1])
check = sys.argv[2]
arguments = ["prog", "a,b", "", "x y", "ü", 'say "hi"', "it's", r"back\slash", "$HOME", "*", "a;b"]


def invoke(*args):
    return subprocess.run([endpoint, *args], input=b"", capture_output=True, timeout=5, env=environment)


def output(*args):
    result = invoke(*args)
    assert result.returncode == 0, (args, result.stderr)
    return result.stdout


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    environment = dict(os.environ, PATH=str(work) + os.pathsep + os.environ["PATH"])
    for status, program in enumerate(["application", "worker", "worker-cli", "runtime", "a", "b", "operator"], start=11):
        helper = work / program
        helper.write_text(f"#!/bin/sh\nexit {status}\n")
        helper.chmod(0o700)
    prog = work / "prog"
    prog.write_text(f"#!{sys.executable}\nimport os, sys\nfor arg in ['prog', *sys.argv[1:]]:\n    os.write(1, os.fsencode(arg) + bytes(1))\n")
    prog.chmod(0o700)
    config = work / "peer.conf"
    config.touch()

    def launch(expected, *options, mode="exec-startup", exit_code=0):
        return output(mode, expected, str(exit_code), "--quiet", "--config-file", str(config), "peer", "remote", *options)

    if check == "quoting":
        command = output("exec-quote", *arguments).decode()
        received = launch(command, "--exec", command, mode="exec-decode")
        assert received == b"".join(arg.encode() + b"\0" for arg in arguments), received
    elif check == "roundtrip":
        command = output("exec-quote", *arguments).decode()
        config.write_bytes(launch(command, "--exec", command, mode="exec-write"))
        launch(command)

        (work / "program with spaces").symlink_to(prog)
        base = ["program with spaces", *arguments[1:]]
        prefix = output("exec-quote", *base)
        levels = ["--log-origin-level=framework=info", "--log-origin-level=application=debug"]

        def read_command(shown):
            template = shown.decode().split("\n\n", 1)[1]
            lines = template.removesuffix("\n\n").split(" \\\n")
            assert all(line and "\n" not in line and line == line.rstrip() for line in lines), lines
            assert not lines[0][0].isspace() and shlex.split(lines[0]) == [str(endpoint)], lines

            # Have the shell parse the displayed command without starting the endpoint.
            script = "set -- " + template + "printf '%s\\0' \"$@\""
            arguments = subprocess.check_output(["/bin/sh", "-ec", script], env=environment, timeout=5)

            return lines, os.fsdecode(arguments).split("\0")[:-1]

        disabled = ["peer", "--disabled=true"]
        for mode in ("standard", "required", "active"):
            shown = output("exec-config", "--config-file", "/dev/null", *disabled, "remote", "--command-line=" + mode)
            _, words = read_command(shown)
            assert words[words.index("peer"):] == disabled, words

        shown = output("exec-config", "--config-file", "/dev/null", "--command-line=complete", *disabled)
        assert b"--exec <OMIT>" in shown, shown

        for size in (100, 101, 256):
            args = [*base, "x" * (size - len(prefix) - 3)]
            command = output("exec-quote", *args).decode()
            assert len(command.encode()) == size
            output("exec-config", "--config-file", "/dev/null", "--write-config", str(config),
                   "peer", "remote", "--exec", command)
            expected = b"".join(os.fsencode(arg) + b"\0" for arg in ["prog", *args[1:]])
            assert launch(command, mode="exec-decode") == expected

            for mode in ("standard", "required", "active", "complete"):
                shown = output("exec-config", "--config-file", str(config), "--command-line=" + mode, *levels)
                lines, words = read_command(shown)
                assert "    peer" in lines and "        remote" in lines, lines
                assert any(line.startswith("            --exec ") for line in lines), lines
                overrides = [line for line in lines if line.lstrip().startswith("--log-origin-level=")]
                assert overrides == ([] if mode == "required" else ["    " + value for value in levels]), lines

                assert words[0] == str(endpoint), words
                displayed = [word for word in words if word.startswith("--log-origin-level=")]
                assert displayed == ([] if mode == "required" else levels), words
                assert words[words.index("--exec") + 1] == command, words
                assert output("exec-decode", command, "0", "--config-file", "/dev/null", *words[1:]) == expected
    elif check == "precedence":
        launch('"application"', exit_code=11)
        file_value = 'worker --verbose "x y"'
        config.write_text("[peer.remote]\nexec='worker --verbose \"x y\"'\n", encoding="utf-8")
        launch(file_value, exit_code=12)
        launch(file_value, mode="exec-post-init", exit_code=12)
        cli_value = '  worker-cli --other "new value"  '
        launch(cli_value, "--exec", cli_value, mode="exec-post-init", exit_code=13)
        config.write_text("")
        launch(cli_value, "--exec", cli_value, exit_code=13)
        launch('"runtime"', "--exec", "operator", mode="exec-runtime", exit_code=14)
        launch("", mode="exec-reset-before")
        launch("", "--exec", "operator", mode="exec-reset-running")
        launch('"b"', mode="exec-queued", exit_code=16)
        launch("operator", "--exec", "operator", mode="exec-queued", exit_code=17)
    elif check == "options":
        command = 'sh -c "printf abc | wc -c"'
        assert launch(command, "--exec", command, mode="exec-decode").strip() == b"3"
        shell_argv = output("exec-quote", "sh", "-c", "printf abc | wc -c").decode()
        assert launch(shell_argv, "--exec", shell_argv, mode="exec-decode").strip() == b"3"
        launch("worker", "--exec", "worker", "--term-timeout", "3", "--kill-timeout", "5", mode="exec-options", exit_code=12)
    elif check == "brackets":
        for value, expected in (("[[aa]]", "[a]"), (" [[aa]]", " [[aa]]"),
                                (' [ -n "$HOME" ]', ' [ -n "$HOME" ]'), ('test -n "$HOME"', 'test -n "$HOME"')):
            launch(expected, "--exec", value, mode="exec-inspect")
    elif check == "invalid":
        for command in (r'prog "x\u0000y"', r'prog "bad\q"'):
            launch(command, "--exec", command, mode="exec-invalid-argument")

        def reject(file_options, cli_options, diagnostic, mode="exec-startup"):
            config.write_text("[peer.remote]\n" + file_options)
            result = invoke(mode, "one", "0", "--quiet", "--config-file", str(config), "peer", "remote", *cli_options)
            assert result.returncode != 0 and diagnostic in result.stderr, (file_options, cli_options, result.stderr)

        reject("", ["--exec", "one", "--exec", "two"], b"[ArgumentMismatch] --exec")
        for options in (["--exec", ""], ["--exec", '"" arg']):
            reject("", options, b"program must not be empty")
        reject("exec=\"\"\n", [], b"program must not be empty")
        reject("exec='\"\" arg'\n", [], b"program must not be empty")
        reject("", [], b"--exec", mode="exec-empty")
        reject("", [], b"--exec", mode="exec-configured")
