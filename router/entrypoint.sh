#!/bin/sh
set -eu

log() { echo "[router] $*"; }

# The order of networks is not guaranteed, so identify the interfaces by
# the IP address assigned to each one. With plain `docker run` the second
# network is connected AFTER the container starts, so wait for it briefly.
i=0
while [ -z "${LAN_IF:-}" ] || [ -z "${WAN_IF:-}" ]; do
    i=$((i + 1))
    if [ "$i" -ge 30 ]; then
        echo "[router] ERROR: could not find both expected interfaces." >&2
        ip -4 addr show >&2
        exit 1
    fi
    sleep 1
    LAN_IF=$(ip -o -4 addr show | awk '$4 ~ /^192\.168\.100\./ {print $2; exit}')
    WAN_IF=$(ip -o -4 addr show | awk '$4 ~ /^10\.0\.0\./ {print $2; exit}')
done

log "LAN  -> ${LAN_IF}  (192.168.100.1)  [DHCP]"
log "WAN  -> ${WAN_IF}  (10.0.0.2)      [NAT]"
log "net.ipv4.ip_forward = $(cat /proc/sys/net/ipv4/ip_forward)"

# ---------------------------------------------------------------
# NAT: everything leaving via WAN is disguised as the router's IP.
# ---------------------------------------------------------------
iptables -t nat -A POSTROUTING -o "$WAN_IF" -j MASQUERADE
iptables -A FORWARD -i "$LAN_IF" -o "$WAN_IF" -j ACCEPT
iptables -A FORWARD -i "$WAN_IF" -o "$LAN_IF" \
    -m state --state RELATED,ESTABLISHED -j ACCEPT

log "NAT rule installed:"
iptables -t nat -L POSTROUTING -n -v

# ---------------------------------------------------------------
# DHCP: run dnsmasq in the foreground so its logs go to stdout.
# ---------------------------------------------------------------
log "Starting dnsmasq on ${LAN_IF} ..."
exec dnsmasq --no-daemon \
    --conf-file=/etc/dnsmasq-demo.conf \
    --interface="$LAN_IF"
