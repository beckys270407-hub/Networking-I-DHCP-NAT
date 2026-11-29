# DHCP and NAT Step by Step — Detailed Explanation

Study guide for the `dhcp-nat-demo` project. Everything below refers to the exact
files and addresses used in this repository.

---

## Table of contents

1. [Architecture: what is actually running](#1-architecture-what-is-actually-running)
2. [DHCP: the DORA exchange](#2-dhcp-the-dora-exchange)
3. [NAT: how MASQUERADE rewrites packets](#3-nat-how-masquerade-rewrites-packets)
4. [Why it is done this way](#4-why-it-is-done-this-way)
5. [Docker Desktop specifics](#5-docker-desktop-specifics)
6. [Reading the evidence in class](#6-reading-the-evidence-in-class)
7. [Troubleshooting and reference commands](#7-troubleshooting-and-reference-commands)
8. [Glossary](#8-glossary)

---

## 1. Architecture: what is actually running

### 1.1 Topology

```text
  ┌──────────────────┐        ┌────────────────────────────┐        ┌──────────────────┐
  │   dhcp-client    │        │      router-nat-dhcp       │        │    wan-server    │
  │                  │        │                            │        │                  │
  │ eth0:            │        │ eth0: 192.168.100.1 (LAN)  │        │ eth0: 10.0.0.10  │
  │  192.168.100.x   │◄──────►│ eth1: 10.0.0.2      (WAN)  │◄──────►│ HTTP :8000       │
  │ (obtained by     │  LAN   │                            │  WAN   │ logs source IP   │
  │  DHCP, not       │  .100.0/24  dnsmasq + iptables     │ 10.0.0.0/24              │
  │  static)         │        │ NET_ADMIN / NET_RAW        │        │                  │
  └──────────────────┘        └────────────────────────────┘        └──────────────────┘
```

- **`lan_net`** (`192.168.100.0/24`) is an isolated Docker bridge. Only `dhcp-client` and the router's LAN interface are on it.
- **`wan_net`** (`10.0.0.0/24`) is a second, separate bridge. Only the router's WAN interface and `wan-server` are on it.
- The **router is the only container attached to both networks**. That is exactly what a real router is: a device with one interface per network that forwards packets between them.

### 1.2 What happens when you run `docker compose up -d`

1. Docker Desktop starts its Linux VM (on Windows/macOS) and creates two bridge networks inside it, backed by Linux bridges (`br-xxxx`). Each bridge gets its own IP (`192.168.100.254` and `10.0.0.1`) — these are the network gateways from Docker's point of view.
2. Docker creates one **network namespace** per container and connects each container to its bridge with a **veth pair** (a virtual cable: one end in the container as `eth0`, the other end plugged into the host bridge).
3. Docker's **IPAM** assigns static addresses to containers *at creation time*. `dhcp-client` initially gets something like `192.168.100.2` and a route via `192.168.100.254`.
4. The router's `entrypoint.sh` detects which interface holds which IP, installs the NAT rules, and starts `dnsmasq` in the foreground.
5. `dhcp-client` just stays alive (`tail -f /dev/null`) so we can `exec` into it later.

### 1.3 Important clarification: Docker has no DHCP server

Docker bridge networks **do not run DHCP**. They assign addresses deterministically through IPAM. So "disabling Docker's DHCP" really means:

- We deliberately gave the client **no static IP** in Compose.
- We set the LAN gateway to `.254` so that our router can own the `.1` address that clients will use as *their* default gateway.
- In the demo we **remove** the IPAM-assigned address with `ip addr flush dev eth0`, making the client behave like a machine that just plugged into the network with no configuration. From that moment on, **our dnsmasq is the only DHCP server on that bridge**.

---

## 2. DHCP: the DORA exchange

DHCP (Dynamic Host Configuration Protocol, UDP) gives a client an IP address, a subnet mask, a default gateway, DNS servers, and a lease time automatically.

- Client port: **UDP 68**
- Server port: **UDP 67**
- The client starts with **no IP**, so it must use **broadcast** (`255.255.255.255`) to find a server.

DORA stands for **D**iscover, **O**ffer, **R**equest, **A**cknowledge. The examples below use `192.168.100.10`, but dnsmasq picks any free address from the pool (for example `.43`), so the exact lease will vary between runs. This is the traffic captured by `demo_dhcp.sh` with:

```bash
tcpdump -i eth0 -nn -s 0 -w /tmp/dora.pcap "port 67 or port 68"
```

### Phase 1 — DISCOVER (client → broadcast)

The client sends a broadcast from `0.0.0.0:68` to `255.255.255.255:67`.

Key fields:

| Field | Value / meaning |
|---|---|
| `xid` | Transaction ID chosen by the client, echoed by the server so replies can be matched |
| `chaddr` | Client MAC address |
| DHCP Message Type (option 53) | `1 = Discover` |
| Requested IP (option 50) | Usually absent on the first Discover |

Because the client has no IP, the packet's source is `0.0.0.0`. The Linux bridge floods the broadcast to every port in `lan_net`, so dnsmasq (in the router container) receives it.

In `tcpdump` it looks like:

```text
IP 0.0.0.0.68 > 255.255.255.255.67: UDP, length 300
    DHCP-Message (53), length 1: Discover
```

### Phase 2 — OFFER (server → client)

dnsmasq picks a free address from `dhcp-range=192.168.100.10,192.168.100.50,...` and offers it.

| Field | Value / meaning |
|---|---|
| `yiaddr` | The offered IP, e.g. `192.168.100.10` |
| DHCP Message Type | `2 = Offer` |
| Option 51 (lease time) | `43200` seconds (12 h) |
| Option 1 (subnet mask) | `255.255.255.0` |
| Option 54 (server identifier) | `192.168.100.1` — tells the client which DHCP server replied |

The offer is normally broadcast too, because the client cannot be reached at an IP yet. The client identifies it by its MAC address and `xid`.

```text
IP 192.168.100.1.67 > 255.255.255.255.68: UDP, length 300
    DHCP-Message (53), length 1: Offer
    Your-IP (50) 192.168.100.10
    Server-ID (54) 192.168.100.1
    Lease-Time (51) 43200
```

### Phase 3 — REQUEST (client → broadcast)

The client broadcasts a Request saying, in effect, *"I accept the offer from server 192.168.100.1, please give me 192.168.100.10"*. It broadcasts rather than unicasting so **all** DHCP servers hear it and any other server that made an offer can withdraw it.

| Field | Value / meaning |
|---|---|
| DHCP Message Type | `3 = Request` |
| Option 50 (requested IP) | `192.168.100.10` |
| Option 54 (server identifier) | `192.168.100.1` |

```text
IP 0.0.0.0.68 > 255.255.255.255.67: UDP, length 300
    DHCP-Message (53), length 1: Request
    Requested-IP (50) 192.168.100.10
    Server-ID (54) 192.168.100.1
```

### Phase 4 — ACKNOWLEDGE (server → client)

dnsmasq confirms and commits the lease in its database.

| Field | Value / meaning |
|---|---|
| DHCP Message Type | `5 = ACK` |
| `yiaddr` | `192.168.100.10` (confirmed) |
| **Option 3 (router)** | `192.168.100.1` — this becomes the client's default route |
| Option 51 | Lease duration |
| Option 1 | Subnet mask |

```text
IP 192.168.100.1.67 > 255.255.255.255.68: UDP, length 300
    DHCP-Message (53), length 1: ACK
    Your-IP (50) 192.168.100.10
    Router (3) 192.168.100.1
    Lease-Time (51) 43200
```

`udhcpc` then runs its script, which:

1. Assigns `192.168.100.10/24` to `eth0`.
2. Adds a default route via `192.168.100.1` (from option 3).
3. Typically updates `/etc/resolv.conf` if a DNS option was received (we intentionally did not send one).

**Verification in the demo:** `ip -4 addr show dev eth0` and `ip route` after the exchange, plus the decoded PCAP and `docker compose logs router-nat-dhcp` (dnsmasq logs with `log-dhcp` print each of the four messages).

---

## 3. NAT: how MASQUERADE rewrites packets

### 3.1 The problem

`192.168.100.10` is a **private address (RFC 1918)**. Such addresses are meaningful only inside `lan_net`; a public server cannot reply to them, and no public router will forward them. The client still needs to reach `10.0.0.10` (our simulated "Internet").

NAT (Network Address Translation) at the router solves this by replacing the private source address with the router's own WAN address while the packet is in transit.

### 3.2 What the router does at startup

`router/entrypoint.sh` installs three rules (after detecting `LAN_IF` and `WAN_IF` by their IPs, because Compose network interface ordering is not guaranteed):

```sh
iptables -t nat -A POSTROUTING -o "$WAN_IF" -j MASQUERADE
iptables -A FORWARD -i "$LAN_IF" -o "$WAN_IF" -j ACCEPT
iptables -A FORWARD -i "$WAN_IF" -o "$LAN_IF" -m state --state RELATED,ESTABLISHED -j ACCEPT
```

| Rule | Purpose |
|---|---|
| `POSTROUTING ... MASQUERADE` | Right before a packet leaves via WAN, replace its source IP with the WAN interface's IP (`10.0.0.2`). Also handles source ports and updates checksums. |
| `FORWARD LAN → WAN ACCEPT` | Allow a packet to pass from one interface of the router to the other. |
| `FORWARD WAN → LAN ESTABLISHED` | Allow only the *replies* to come back, not arbitrary inbound connections. |

`net.ipv4.ip_forward=1` (set through Compose `sysctls`) is the kernel switch that enables forwarding at all. Without both this and the FORWARD rules, packets are dropped even if the NAT rule exists.

### 3.3 Life of one HTTP request

Follow `demo_nat.sh`, which runs `curl http://10.0.0.10:8000/` on `dhcp-client`:

**Step A — in the client**

```text
src 192.168.100.10:40000  →  dst 10.0.0.10:8000
```

The default route (`via 192.168.100.1`) sends the frame to the router's LAN MAC address.

**Step B — inside the router's network namespace**

1. The packet arrives on the LAN interface. The kernel's forwarding logic decides it must leave via the WAN interface.
2. `FORWARD` allows LAN → WAN.
3. `conntrack` creates a connection-tracking entry:
   `192.168.100.10:40000 → 10.0.0.10:8000` becomes `10.0.0.2:<port> → 10.0.0.10:8000`.
4. In `POSTROUTING`, `MASQUERADE` rewrites the source IP to `10.0.0.2` (the address of the outgoing interface) and recalculates the IP/TCP checksums.

The packet that leaves the router is now:

```text
src 10.0.0.2:<port>  →  dst 10.0.0.10:8000
```

**Step C — at the WAN server**

`server.py` reads `self.client_address[0]`. That value is the *layer-3 source it sees*, i.e. **`10.0.0.2`**, not `192.168.100.10`. It prints and appends it to `/var/log/requests.log` and returns it in the JSON response:

```json
{
  "message": "Hello from wan-server (WAN / simulated Internet)",
  "source_ip_seen_by_wan_server": "10.0.0.2",
  "requested_path": "/",
  "note": "If you see 10.0.0.2, the router translated the private 192.168.100.x address using NAT/MASQUERADE."
}
```

**Step D — the reply**

`10.0.0.10:8000 → 10.0.0.2:<port>` returns to the router. `conntrack` finds the existing entry, reverses the translation, and restores the destination to `192.168.100.10:40000`. The `FORWARD ... ESTABLISHED` rule lets it through, and the client receives the reply — completely unaware that its address was translated.

### 3.4 Seeing the translation with counters

```bash
docker compose exec router-nat-dhcp iptables -t nat -L POSTROUTING -n -v
```

The `pkts` and `bytes` counters of the MASQUERADE rule increase by one packet each time the client contacts the WAN. This is direct evidence that the rule is matching, not just present.

`MASQUERADE` is a special form of `SNAT`: instead of hard-coding `--to-source 10.0.0.2`, it looks up the outgoing interface's address dynamically. That is ideal here because the WAN address can change (it is assigned by Docker), and it mirrors real home routers whose public IP is assigned by an ISP.

---

## 4. Why it is done this way

### 4.1 Why DHCP instead of static addresses — scalability

Configuring each machine by hand does not scale: with hundreds of devices you get typos, duplicate addresses, stale records, and a support burden. DHCP provides:

- **Automatic assignment** from a managed pool (`192.168.100.10-50`).
- **Leases** with an expiration time (12 h here), so addresses of departed devices are reclaimed automatically.
- **Central configuration delivery**: gateway (option 3), DNS, mask — one change on the server updates every client.
- **Predictability**: a defined range keeps servers/printers (e.g. `.1`) outside the pool.

For the class, forcing a fresh DORA makes the invisible visible: students see the four messages, the offered address, and the learned gateway.

### 4.2 Why NAT is needed — RFC 1918

RFC 1918 reserves `10.0.0.0/8`, `172.16.0.0/12`, and `192.168.0.0/16` for private use. They are **not routable on the public Internet**: no public router advertises them, and two organizations can reuse the same ranges without collision. Two consequences:

1. A private-only host cannot be reached directly from outside — good for security and address conservation.
2. To *initiate* outbound connections, its packets must be translated to a globally meaningful address. That is NAT's job.

MASQUERADE also hides internal topology: the outside world sees one address (`10.0.0.2`) for all LAN clients, and `conntrack` keeps track of which internal host owns each connection. This is exactly how a home router lets many devices share one ISP-assigned public IP.

### 4.3 Why `NET_ADMIN`, `NET_RAW`, `sysctls`, and isolated bridges

| Mechanism | Why it is needed here |
|---|---|
| `cap_add: NET_ADMIN` | Required to modify `iptables` rules and network configuration inside the container's network namespace. Without it, `iptables -A` fails with "Operation not permitted". |
| `cap_add: NET_RAW` | DHCP servers/clients and `tcpdump` use **raw sockets** to craft and capture link-layer packets. Without it, `tcpdump` cannot open `eth0` in promiscuous mode and DHCP packets cannot be sent/received at the required level. |
| `sysctls: net.ipv4.ip_forward=1` | `/proc/sys` is read-only inside containers even with `NET_ADMIN`. Docker applies namespaced sysctls when creating the container. This one turns the router into an actual forwarding device instead of just a host with two IPs. |
| Two isolated bridge networks | They simulate two distinct physical networks/L2 broadcast domains. Broadcasts from the DHCP client stay in `lan_net`; the WAN server never sees them. Only the router spans both, forcing all traffic to cross a "routing" point where NAT can be applied. This is the closest safe simulation of real network hardware without privileged networking on the host. |
| `dnsmasq` with `port=0` and `bind-interfaces` | Gives us a real, observable DHCP server while avoiding a DNS conflict with Docker's embedded DNS at `127.0.0.11`. |

Note that we do **not** use `privileged: true`. Granting only the two required capabilities follows the principle of least privilege and works consistently in Docker Desktop.

---

## 5. Docker Desktop specifics

- On Windows/macOS, all containers and bridges live inside Docker Desktop's **Linux VM**. The `docker compose exec` commands reach them from the host.
- A **veth pair** connects each container to the bridge. Broadcast frames are flooded across the bridge, so the DHCP Discover from `dhcp-client` reaches dnsmasq in the router container even though they are separate containers.
- Docker adds its own iptables rules in the host/VM namespace to allow traffic between containers on the same bridge. Our rules live in the **router's own network namespace** and do not modify the host firewall.
- The scripts use **LF** line endings and are meant to be run from **Git Bash**, **WSL2**, Linux, or macOS. `.gitattributes` keeps them LF if you clone the project on Windows.
- `docker compose cp dhcp-client:/tmp/dora.pcap ./dora.pcap` copies the capture out of the container so it can be opened in Wireshark on the host.

---

## 6. Reading the evidence in class

Suggested narration while the scripts run:

1. **Before DORA:** "Here is the IP Docker gave the client via IPAM. Notice it is not DHCP — we will throw it away."
2. **During DORA:** "Watch the four lines: Discover (0.0.0.0 → broadcast), Offer (server proposes .10), Request (client accepts), ACK (server confirms and also gives the gateway .1)."
3. **After DORA:** "The client now has `192.168.100.10` and a default route via the router — it learned both without typing a single command."
4. **During NAT:** "The client sends to `10.0.0.10`, but look at the WAN server: it sees `10.0.0.2`. The router rewrote the source address."
5. **Counters:** "Every request increments the MASQUERADE packet counter, so the rule is really being used."
6. **Conclusion:** "Private `192.168.100.x` cannot travel on the Internet; NAT lets it borrow the router's public identity for the duration of the connection."

---

## 7. Troubleshooting and reference commands

| Problem | Explanation / fix |
|---|---|
| `tcpdump` shows no DORA | The client may still have its IPAM address. Run `ip addr flush dev eth0` inside `dhcp-client` and retry `udhcpc`. |
| `udhcpc` times out | Check `docker compose logs router-nat-dhcp`; confirm dnsmasq is listening on the LAN interface and that no other DHCP server exists on `lan_net`. |
| `curl` cannot reach `10.0.0.10` | Check the default route on the client (`ip route`) and that `ip_forward` is `1` on the router. |
| WAN server shows the private IP | The MASQUERADE rule is missing or is bound to the wrong interface; re-check `iptables -t nat -L POSTROUTING -n -v`. |
| Script fails with `$'\r'` errors | Line endings became CRLF. Run `dos2unix scripts/*.sh` or restore them from `.gitattributes`. |

Useful one-liners:

```bash
docker compose logs -f router-nat-dhcp                       # watch DHCP in real time
docker compose exec dhcp-client ip addr show dev eth0        # client IP
docker compose exec dhcp-client ip route                     # learned default route
docker compose exec router-nat-dhcp iptables -t nat -L -n -v # all NAT rules + counters
docker compose exec wan-server cat /var/log/requests.log     # source IPs seen publicly
```

---

## 8. Glossary

| Term | Meaning |
|---|---|
| **DORA** | Discover, Offer, Request, ACK — the four-message DHCP handshake. |
| **DHCP option 3** | Default gateway handed to the client. |
| **RFC 1918** | The standard defining private, non-publicly-routable IPv4 ranges. |
| **Lease** | A time-limited IP assignment; the client must renew it. |
| **MASQUERADE** | iptables target that SNATs packets to the outgoing interface's dynamic address. |
| **conntrack** | Kernel subsystem that tracks connections so reply packets can be reverse-translated. |
| **veth pair** | Virtual Ethernet "cable" connecting a container to a Docker bridge. |
| **Network namespace** | An isolated copy of the Linux network stack (interfaces, routes, iptables) per container. |
| **NET_ADMIN / NET_RAW** | Linux capabilities allowing network configuration and raw packet access. |
