#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# LIVE DHCP DEMO (DORA)
# Run from Git Bash / WSL / Linux:
#     bash scripts/demo_dhcp.sh
# ---------------------------------------------------------------------------
set -euo pipefail
cd "$(dirname "$0")/.."

# Make sure the containers exist, even if a previous session ran `down`.
docker compose up -d >/dev/null

separator() { printf '\n===== %s =====\n' "$1"; }

separator "0) Running containers"
docker compose ps

separator "1) Initial state: IP assigned by Docker IPAM (NOT DHCP)"
docker compose exec -T dhcp-client sh -c 'ip -4 -o addr show dev eth0; echo; ip route'

separator "2) DORA: tcpdump capture while the client requests an IP"
docker compose exec -T dhcp-client sh -c '
  set -e
  rm -f /tmp/dora.pcap /tmp/udhcpc.log /tmp/tcpdump.log
  tcpdump -i eth0 -nn -s 0 -w /tmp/dora.pcap "port 67 or port 68" \
      >/tmp/tcpdump.log 2>&1 &
  TDPID=$!
  sleep 2
  echo "--> Dropping the Docker IP and starting DHCP DISCOVER..."
  ip addr flush dev eth0
  ip neigh flush dev eth0 2>/dev/null || true
  udhcpc -i eth0 -n -q -t 5 -T 2 >/tmp/udhcpc.log 2>&1 || true
  sleep 1
  kill -INT "$TDPID" 2>/dev/null || true
  wait "$TDPID" 2>/dev/null || true

  echo "--> IP obtained AFTER the DORA exchange:"
  ip -4 -o addr show dev eth0
  echo "--> Default route learned from DHCP option 3:"
  ip route
  echo "--> udhcpc output:"
  cat /tmp/udhcpc.log
  echo
  echo "--> DECODED CAPTURE (Discover / Offer / Request / ACK):"
  tcpdump -nn -vv -tt -r /tmp/dora.pcap 2>/dev/null || true
  echo
  echo "--> Note: /tmp/dora.pcap stays in the container for Wireshark:"
  echo "    docker compose cp dhcp-client:/tmp/dora.pcap ./dora.pcap"
'

separator "3) dnsmasq logs on the router (server side of DORA)"
docker compose logs --tail=40 router-nat-dhcp

separator "4) Next step"
echo "Run:  bash scripts/demo_nat.sh"
