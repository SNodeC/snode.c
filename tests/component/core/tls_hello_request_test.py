# SPDX-License-Identifier: MIT OR LGPL-3.0-or-later
"""A TLS 1.2 peer which accepts warning no_renegotiation and keeps the original session."""
import ctypes as c
from ctypes.util import find_library
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

library = find_library("gnutls")
if not library:
    print("GnuTLS is required for the peer that continues after a renegotiation refusal")
    sys.exit(77)
lib = c.CDLL(library)


def function(name, result, *arguments):
    fn = getattr(lib, "gnutls_" + name)
    fn.restype = result
    fn.argtypes = arguments
    return fn


handle = c.c_void_p
strerror = function("strerror", c.c_char_p, c.c_int)


def check(result):
    if result < 0:
        raise RuntimeError(strerror(result).decode())
    return result


with tempfile.TemporaryDirectory() as directory, socket.socket() as listener:
    cert, key = [os.fsencode(Path(directory) / name) for name in ("cert.pem", "key.pem")]
    subprocess.run(["openssl", "req", "-new", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-nodes", "-subj", "/CN=localhost",
                    "-days", "1", "-out", cert, "-keyout", key], capture_output=True, check=True)
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(8)
    client = subprocess.Popen([sys.argv[1], "hello-request", str(listener.getsockname()[1])])
    try:
        conn, _ = listener.accept()
        with conn:
            conn.setblocking(True)
            session, credentials = handle(), handle()
            check(function("global_init", c.c_int)())
            check(function("init", c.c_int, c.POINTER(handle), c.c_uint)(c.byref(session), 1))  # GNUTLS_SERVER
            check(function("certificate_allocate_credentials", c.c_int, c.POINTER(handle))(c.byref(credentials)))
            try:
                check(function("certificate_set_x509_key_file", c.c_int, handle, c.c_char_p, c.c_char_p, c.c_int)(
                    credentials, cert, key, 1))  # GNUTLS_X509_FMT_PEM
                check(function("credentials_set", c.c_int, handle, c.c_uint, handle)(session, 1, credentials))  # GNUTLS_CRD_CERTIFICATE
                check(function("priority_set_direct", c.c_int, handle, c.c_char_p, handle)(
                    session, b"NORMAL:-VERS-ALL:+VERS-TLS1.2", None))
                function("transport_set_int2", None, handle, c.c_int, c.c_int)(session, conn.fileno(), conn.fileno())
                check(function("handshake", c.c_int, handle)(session))
                check(function("rehandshake", c.c_int, handle)(session))

                send = function("record_send", c.c_ssize_t, handle, handle, c.c_size_t)
                receive = function("record_recv", c.c_ssize_t, handle, handle, c.c_size_t)
                buffer = c.create_string_buffer(32)
                # Read the alert before sending the first application byte.
                assert receive(session, buffer, len(buffer)) == -16  # GNUTLS_E_WARNING_ALERT_RECEIVED
                assert function("alert_get", c.c_int, handle)(session) == 100  # no_renegotiation
                assert send(session, b"question", 8) == 8
                count = check(receive(session, buffer, len(buffer)))
                assert buffer.raw[:count] == b"answer"
                assert send(session, b"confirmed", 9) == 9
                assert client.wait(timeout=8) == 0
            finally:
                function("deinit", None, handle)(session)
                function("certificate_free_credentials", None, handle)(credentials)
                function("global_deinit", None)()
    finally:
        if client.poll() is None:
            client.kill()
            client.wait()
