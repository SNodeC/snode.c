from pathlib import Path
import os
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
