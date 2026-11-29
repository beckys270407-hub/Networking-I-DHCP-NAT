FROM alpine:3.20

# busybox already provides udhcpc (DHCP client) and ping; add the rest.
RUN apk add --no-cache iproute2 tcpdump curl bind-tools

COPY entrypoint.sh /usr/local/bin/entrypoint.sh
RUN chmod +x /usr/local/bin/entrypoint.sh

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
