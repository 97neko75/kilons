#!/usr/bin/env python3
"""Local TLS integration tests for the hosted curl and wget builds."""
import http.server
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading

bindir = Path(sys.argv[1]).resolve()

def command(name, args, env, success=True):
    p = subprocess.run([str(bindir / name), *args], env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
    if (p.returncode == 0) != success:
        raise AssertionError(f"{name} {args}: exit {p.returncode}: {p.stderr!r}")
    return p.stdout

class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/body")
            self.end_headers()
        elif self.path == "/downgrade":
            self.send_response(302)
            self.send_header("Location", "http://localhost/unsafe")
            self.end_headers()
        else:
            self.send_response(200)
            self.send_header("Content-Length", "10")
            self.end_headers()
            self.wfile.write(b"secure tls")
    def log_message(self, *args):
        pass

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    fixtures = Path(__file__).resolve().parent / "fixtures/tls"
    ca, key, cert = (fixtures / x for x in ("ca.pem", "server.key", "server.pem"))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert, key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
    env = dict(os.environ, SSL_CERT_FILE=str(ca))
    url = f"https://localhost:{server.server_port}"
    try:
        assert command("curl", ["-L", url + "/redirect"], env) == b"secure tls"
        assert command("wget", ["-q", "-O", "-", url + "/body"], env) == b"secure tls"
        command("curl", ["-fL", url + "/downgrade"], env, False)
        command("curl", [url + "/body"], dict(env, SSL_CERT_FILE=str(d / "missing")), False)
        command("curl", [f"https://127.0.0.1:{server.server_port}/body"], env, False)
        # A valid chain with the wrong DNS SAN must be rejected.
        context.load_cert_chain(fixtures / "wrong.pem", key)
        command("curl", [url + "/body"], env, False)
    finally:
        server.shutdown(); server.server_close(); thread.join()
print("HTTPS: verified chain, hostname rejection, missing CA, redirects, downgrade rejection PASS")
