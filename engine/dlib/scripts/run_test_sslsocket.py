#!/usr/bin/env python3
"""Run the Apple socket tests against a local HTTPS server."""

from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import threading


class Handler(BaseHTTPRequestHandler):
    def do_HEAD(self):
        self.send_response(200)
        self.end_headers()

    do_GET = do_HEAD


executable, ca_bundle, *args = sys.argv[1:]
with tempfile.TemporaryDirectory() as directory:
    cert = Path(directory) / 'localhost.pem'
    key = Path(directory) / 'localhost.key'
    subprocess.run(['/usr/bin/openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                    '-days', '1', '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost',
                    '-addext', 'extendedKeyUsage=serverAuth', '-keyout', key, '-out', cert], check=True)

    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert, key)
    with HTTPServer(('127.0.0.1', 0), Handler) as server:
        server.socket = context.wrap_socket(server.socket, server_side=True)
        config = Path(directory) / 'test.cfg'
        config.write_text(f'[server]\nsocket_tls={server.server_port}\ncert={cert}\n'
                          f'ca_bundle={Path(ca_bundle).resolve()}\n')
        threading.Thread(target=server.serve_forever, daemon=True).start()
        sys.exit(subprocess.call([executable, config, *args], timeout=30))
