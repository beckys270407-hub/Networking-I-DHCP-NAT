#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# LIVE NAT DEMO
# Run from Git Bash / WSL / Linux:
#     bash scripts/demo_nat.sh     (best after demo_dhcp.sh)
# ---------------------------------------------------------------------------
set -euo pipefail
cd "$(dirname "$0")/.."

# Make sure the containers exist, even if a previous session ran `down`.
docker compose up -d >/dev/null

separator() { printf '\n===== %s =====\n' "$1"; }

separator "0) Ensure the private IP and gateway came from DHCP"
# A default route alone is not enough: after a container is recreated, Docker
# gives the client 192.168.100.2 with gateway .254, which cannot reach wan_net.
if ! docker compose exec -T dhcp-client sh -c \
        'ip route | grep -q "default via 192.168.100.1"'; then
    echo "Gateway is not the DHCP router (.1): requesting an IP over DHCP first..."
    docker compose exec -T dhcp-client sh -c \
        'ip addr flush dev eth0 2>/dev/null || true; ip neigh flush dev eth0 2>/dev/null || true; udhcpc -i eth0 -n -q -t 5 -T 2'
fi
docker compose exec -T dhcp-client sh -c 'ip -4 -o addr show dev eth0; echo; ip route'

separator "1) Private client sends an HTTP request to the 'Internet'"
docker compose exec -T dhcp-client sh -c \
    'curl -sS --max-time 10 http://10.0.0.10:8000/; echo'

separator "2) NAT counters on the router (POSTROUTING + FORWARD)"
docker compose exec -T router-nat-dhcp sh -c \
    'iptables -t nat -L POSTROUTING -n -v; echo; iptables -L FORWARD -n -v'

separator "3) WAN server log: the source IP IT saw"
docker compose exec -T wan-server sh -c 'cat /var/log/requests.log'

separator "4) Extra: ping from the private LAN to the WAN"
docker compose exec -T dhcp-client sh -c 'ping -c 3 -W 1 10.0.0.10 || true'

separator "5) Conclusion"
echo "The client is 192.168.100.x (RFC 1918, not routable on the Internet),"
echo "but wan-server logged 10.0.0.2 -> NAT/MASQUERADE translation in action."
