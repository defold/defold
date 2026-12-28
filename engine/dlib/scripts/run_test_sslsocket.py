#!/usr/bin/env python3
"""Run the Apple SSL socket tests with a temporary CA and loopback TLS server."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header('Content-Length', '0')
        self.end_headers()


def server_context(workdir):
    def openssl(*args):
        result = subprocess.run(['/usr/bin/openssl', *args], cwd=workdir, stderr=subprocess.PIPE, text=True)
        if result.returncode:
            raise RuntimeError(result.stderr)

    openssl('req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1',
            '-subj', '/CN=Defold test CA', '-addext', 'basicConstraints=critical,CA:TRUE',
            '-addext', 'keyUsage=critical,keyCertSign,cRLSign', '-keyout', 'ca.key', '-out', 'ca.pem')
    openssl('req', '-newkey', 'rsa:2048', '-nodes', '-subj', '/CN=localhost',
            '-keyout', 'server.key', '-out', 'server.csr')
    (workdir / 'server.ext').write_text('subjectAltName=DNS:localhost,IP:127.0.0.1\nextendedKeyUsage=serverAuth\n')
    openssl('x509', '-req', '-in', 'server.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key',
            '-CAcreateserial', '-days', '1', '-extfile', 'server.ext', '-out', 'server.pem')
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(workdir / 'server.pem', workdir / 'server.key')
    return context


def run_test(executable, ca_bundle, *args):
    with tempfile.TemporaryDirectory(prefix='defold-test-sslsocket-') as directory:
        workdir = Path(directory)
        context = server_context(workdir)
        with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, socket.socket() as stalled:
            server.socket = context.wrap_socket(server.socket, server_side=True)
            # The second listener completes TCP connections but never answers the TLS ClientHello.
            stalled.bind(('127.0.0.1', 0))
            stalled.listen()
            config = workdir / 'test.cfg'
            config.write_text(f'[server]\nip=127.0.0.1\nsocket_tls={server.server_port}\n'
                              f'socket_tls_test={stalled.getsockname()[1]}\n'
                              f'ca={workdir / "ca.pem"}\nother_ca={Path(ca_bundle).resolve()}\n')
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                return subprocess.call([executable, str(config), *args], cwd=workdir, timeout=30)
            finally:
                server.shutdown()


if __name__ == '__main__':
    sys.exit(run_test(*sys.argv[1:]))
