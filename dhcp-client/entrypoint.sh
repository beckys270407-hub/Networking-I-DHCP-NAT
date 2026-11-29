#!/bin/sh
set -eu

echo "[dhcp-client] Container started."
echo "[dhcp-client] Initial IP assigned by Docker IPAM (NOT by DHCP yet):"
ip -4 -o addr show dev eth0 || true
echo "[dhcp-client] For the demo run: bash scripts/demo_dhcp.sh"

# Keep the container alive so `docker compose exec` works.
exec tail -f /dev/null
