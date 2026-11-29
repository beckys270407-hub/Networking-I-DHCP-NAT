FROM alpine:3.20

# dnsmasq -> DHCP server | iptables -> NAT | iproute2 -> network inspection
RUN apk add --no-cache dnsmasq iptables iproute2

COPY dnsmasq.conf /etc/dnsmasq-demo.conf
COPY entrypoint.sh /usr/local/bin/entrypoint.sh
RUN chmod +x /usr/local/bin/entrypoint.sh

# DHCP listens on UDP/67 (bound to the LAN interface in entrypoint.sh)
EXPOSE 67/udp

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
