#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Serve the browser build of genie (spec/20_webassembly/DESIGN.md).

The build uses pthreads, i.e. SharedArrayBuffer, which browsers only enable
for cross-origin-isolated pages -- so every response carries the COOP/COEP
headers. Plain `python -m http.server` won't do.

    python3 tools/wasm/serve.py build-wasm/app --port 8000
    # then open http://127.0.0.1:8000/genie.html

--cors serves files to pages of any other site too (Access-Control-Allow-Origin),
as a host of game data files must for genie.html?package=<URL>
(docs/releases.md).
"""
import argparse
import functools
import http.server
import sys


class IsolatedHandler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".wasm": "application/wasm",
        ".js": "text/javascript",
        ".data": "application/octet-stream",
    }

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        if self.server.cors:
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Cross-Origin-Resource-Policy", "cross-origin")
        else:
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()

    def log_message(self, fmt, *args):
        if not self.server.quiet:
            super().log_message(fmt, *args)


def make_server(directory, host="127.0.0.1", port=8000, quiet=False, cors=False):
    """Return a ThreadingHTTPServer serving `directory` (port 0 = any free port);
    with `cors`, to pages of other sites too."""
    handler = functools.partial(IsolatedHandler, directory=directory)
    server = http.server.ThreadingHTTPServer((host, port), handler)
    server.quiet = quiet
    server.cors = cors
    return server


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("directory", nargs="?", default="build-wasm/app")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--cors", action="store_true", help="allow pages of other sites to fetch the files")
    args = parser.parse_args(argv)
    server = make_server(args.directory, args.host, args.port, cors=args.cors)
    print(f"Serving {args.directory} at http://{args.host}:{server.server_port}/genie.html", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
