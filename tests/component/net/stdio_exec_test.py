import os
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

    def attach(expected, *options, mode="exec-startup"):
        return output(mode, expected, "--quiet", "--config-file", str(config), "peer", "local", *options)

    if check == "quoting":
        command = output("exec-quote", *arguments).decode()
        assert command == " ".join("'" + arg.replace("'", "'\\''") + "'" for arg in arguments)
        assert output("exec-quote") == b""
        (work / "prog").symlink_to(endpoint)
        env = dict(os.environ, PATH=directory + os.pathsep + os.environ["PATH"])
        result = subprocess.run(["/bin/sh", "-c", command], cwd=work, env=env, capture_output=True, check=True)
        assert result.stdout == b"".join(arg.encode() + b"\0" for arg in arguments), result.stdout
    elif check == "roundtrip":
        command = output("exec-quote", *arguments).decode()
        config.write_bytes(attach(command, "--exec", command, mode="exec-write"))
        attach(command)
    elif check == "precedence":
        attach("'application'")
        file_value = 'worker --verbose "x y"'
        config.write_text("[peer.local]\nexec='worker --verbose \"x y\"'\n", encoding="utf-8")
        attach(file_value)
        cli_value = '  worker-cli --other "new value"  '
        attach(cli_value, "--exec", cli_value)
        config.write_text("")
        attach(cli_value, "--exec", cli_value)
        attach("'runtime'", "--exec", "operator", mode="exec-runtime")
        attach("'b'", mode="exec-queued")
        attach("operator", "--exec", "operator", mode="exec-queued")
    elif check == "selection":
        attach("worker", "--exec", "worker", mode="exec-configured")
        attach("", "--exec", "")
        for fd, value in (("--input-fd", "0"), ("--output-fd", "1")):
            attach("'application'", fd, value)
            attach("", fd, value, mode="exec-configured")
        attach("'application'", "--input-fd", "3", "--output-fd", "4")
        attach("", "--input-fd", "0", "--output-fd", "1", mode="exec-configured")
        config.write_text("[peer.local]\ninput-fd=0\noutput-fd=1\n")
        attach("'application'")
        attach("", mode="exec-configured")
        config.write_text("")
        for mode in ("exec-address", "exec-fds"):
            attach("worker", "--exec", "worker", mode=mode)
    elif check == "brackets":
        for value, expected in (("[[aa]]", "[a]"), (" [[aa]]", " [[aa]]"),
                                (' [ -n "$HOME" ]', ' [ -n "$HOME" ]'), ('test -n "$HOME"', 'test -n "$HOME"')):
            attach(expected, "--exec", value)
    elif check == "invalid":
        def reject(file_options, cli_options, diagnostic):
            config.write_text("[peer.local]\n" + file_options)
            result = invoke("exec-startup", "one", "--quiet", "--config-file", str(config), "peer", "local", *cli_options)
            assert result.returncode != 0 and diagnostic in result.stderr, (file_options, cli_options, result.stderr)

        reject("", ["--exec", "one", "--exec", "two"], b"[ArgumentMismatch] --exec")
        for fd, value in (("input-fd", "0"), ("output-fd", "1")):
            reject("", ["--exec", "one", "--" + fd, value], b"[ExcludesError]")
            reject("exec=one\n" + fd + "=" + value + "\n", [], b"[ExcludesError]")
            reject("exec=one\n", ["--" + fd, value], b"[ExcludesError]")
            reject(fd + "=" + value + "\n", ["--exec", "one"], b"[ExcludesError]")
        reject("", ["--exec", "", "--input-fd", "0"], b"[ExcludesError]")
