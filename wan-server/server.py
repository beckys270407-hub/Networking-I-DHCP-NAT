#!/usr/bin/env python3
"""Simulated 'public' HTTP server that returns and logs the source IP it sees.

If the client connects from 192.168.100.x but this server sees 10.0.0.2,
we have proven that the router performed NAT (MASQUERADE).
"""

from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json

LOG_FILE = "/var/log/requests.log"


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def _log(self, detail: str) -> None:
        line = (
            f"{datetime.now(timezone.utc).isoformat()} "
            f"| SOURCE_IP={self.client_address[0]} "
            f"| SOURCE_PORT={self.client_address[1]} "
            f"| {detail}\n"
        )
        print(line, end="", flush=True)
        with open(LOG_FILE, "a", encoding="utf-8") as log_file:
            log_file.write(line)

    def do_GET(self) -> None:
        source_ip = self.client_address[0]
        payload = json.dumps(
            {
                "message": "Hello from wan-server (WAN / simulated Internet)",
                "source_ip_seen_by_wan_server": source_ip,
                "requested_path": self.path,
                "note": (
                    "If you see 10.0.0.2, the router translated the private "
                    "192.168.100.x address using NAT/MASQUERADE."
                ),
                "utc_time": datetime.now(timezone.utc).isoformat(),
            },
            ensure_ascii=False,
            indent=2,
        ).encode("utf-8")

        self._log(f"GET {self.path} -> replied to {source_ip}")
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    # We use our own log format in _log() instead of the default one.
    def log_message(self, fmt: str, *args: object) -> None:
        return


if __name__ == "__main__":
    with open(LOG_FILE, "a", encoding="utf-8") as log_file:
        log_file.write("=== wan-server: log started ===\n")
    print("wan-server listening on http://0.0.0.0:8000", flush=True)
    ThreadingHTTPServer(("0.0.0.0", 8000), Handler).serve_forever()
