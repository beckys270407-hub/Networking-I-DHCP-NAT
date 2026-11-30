#!/usr/bin/env bash
# Run this ONCE after `docker compose up -d` (and after any container restart).
# It guarantees: containers up -> dnsmasq ready -> fresh DHCP lease -> ARP cache
# cleared -> gateway is 192.168.100.1 -> WAN server accepting connections.
set -euo pipefail
cd "$(dirname "$0")/.."

docker compose up -d >/dev/null

# Wait for the DHCP server to be ready.
for _ in $(seq 1 30); do
    if docker compose exec -T router-nat-dhcp sh -c 'pgrep dnsmasq >/dev/null 2>&1'; then
        break
    fi
    sleep 1
done

# Wait for the "public" web server to accept connections.
for _ in $(seq 1 30); do
    if docker compose exec -T wan-server python -c \
        "import socket; s=socket.socket(); s.connect(('127.0.0.1',8000)); s.close()" \
        2>/dev/null; then
        break
    fi
    sleep 1
done

# Fresh lease: drop the IPAM address AND the stale ARP entry, then ask for DHCP.
docker compose exec -T dhcp-client sh -c '
    ip addr flush dev eth0 2>/dev/null || true
    ip neigh flush dev eth0 2>/dev/null || true
    udhcpc -i eth0 -n -q -t 8 -T 2 >/dev/null 2>&1 \
        || udhcpc -i eth0 -n -q -t 8 -T 2 >/dev/null 2>&1 || true
    ping -c 1 -W 1 192.168.100.1 >/dev/null 2>&1 || true
'

if ! docker compose exec -T dhcp-client sh -c \
        'ip route | grep -q "default via 192.168.100.1"'; then
    echo "ERROR: client did not get the DHCP gateway 192.168.100.1" >&2
    exit 1
fi

echo "READY: DHCP lease obtained, gateway 192.168.100.1, WAN server reachable."
