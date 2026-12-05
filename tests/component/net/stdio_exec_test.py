from pathlib import Path
import subprocess
import sys
import tempfile


endpoint = Path(sys.argv[1])
check = sys.argv[2]
arguments = ["prog", "a,b", "", "x y", "ü", 'say "hi"', "it's", r"back\slash", "$HOME", "*", "a;b"]


def invoke(*args):
    return subprocess.run([endpoint, *args], input=b"", capture_output=True, timeout=5)


def output(*args):
    result = invoke(*args)
    assert result.returncode == 0, (args, result.stderr)
    return result.stdout


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    config = work / "peer.conf"
    config.touch()

    def launch(expected, *options, mode="exec-startup"):
        return output(mode, expected, "--quiet", "--config-file", str(config), "peer", "remote", *options)

    if check == "quoting":
        command = output("exec-quote", *arguments).decode()
        received = launch(command, "--exec", command, mode="exec-decode")
        assert received == b"".join(arg.encode() + b"\0" for arg in arguments), received
    elif check == "roundtrip":
        command = output("exec-quote", *arguments).decode()
        config.write_bytes(launch(command, "--exec", command, mode="exec-write"))
        launch(command)
    elif check == "precedence":
        launch('"application"')
        file_value = 'worker --verbose "x y"'
        config.write_text("[peer.remote]\nexec='worker --verbose \"x y\"'\n", encoding="utf-8")
        launch(file_value)
        launch(file_value, mode="exec-post-init")
        cli_value = '  worker-cli --other "new value"  '
        launch(cli_value, "--exec", cli_value, mode="exec-post-init")
        config.write_text("")
        launch(cli_value, "--exec", cli_value)
        launch('"runtime"', "--exec", "operator", mode="exec-runtime")
        launch("", mode="exec-reset-before")
        launch("", "--exec", "operator", mode="exec-reset-running")
        launch('"b"', mode="exec-queued")
        launch("operator", "--exec", "operator", mode="exec-queued")
    elif check == "options":
        command = 'sh -c "a | b"'
        assert launch(command, "--exec", command, mode="exec-decode") == b"sh\x00-c\x00a | b\x00"
        shell_argv = output("exec-quote", "sh", "-c", "a | b").decode()
        assert launch(shell_argv, "--exec", shell_argv, mode="exec-decode") == b"sh\x00-c\x00a | b\x00"
        launch("worker", "--exec", "worker", "--term-timeout", "3", "--kill-timeout", "5", mode="exec-options")
    elif check == "brackets":
        for value, expected in (("[[aa]]", "[a]"), (" [[aa]]", " [[aa]]"),
                                (' [ -n "$HOME" ]', ' [ -n "$HOME" ]'), ('test -n "$HOME"', 'test -n "$HOME"')):
            launch(expected, "--exec", value)
    elif check == "invalid":
        def reject(file_options, cli_options, diagnostic, mode="exec-startup"):
            config.write_text("[peer.remote]\n" + file_options)
            result = invoke(mode, "one", "--quiet", "--config-file", str(config), "peer", "remote", *cli_options)
            assert result.returncode != 0 and diagnostic in result.stderr, (file_options, cli_options, result.stderr)

        reject("", ["--exec", "one", "--exec", "two"], b"[ArgumentMismatch] --exec")
        for options in (["--exec", ""], ["--exec", '"" arg']):
            reject("", options, b"program must not be empty")
        reject("exec=\"\"\n", [], b"program must not be empty")
        reject("exec='\"\" arg'\n", [], b"program must not be empty")
        reject("", [], b"--exec", mode="exec-empty")
        reject("", [], b"--exec", mode="exec-configured")
