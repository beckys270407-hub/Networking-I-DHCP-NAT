# DHCP + NAT Live Demo with Docker Desktop

A small educational project to show, step by step and in a live class, two fundamental protocols:

1. **DHCP** — the **DORA** process (Discover → Offer → Request → Acknowledge), captured with `tcpdump`.
2. **NAT** — how `MASQUERADE` translates the client's private IP (`192.168.100.x`) into the router's simulated public IP (`10.0.0.2`) as seen by a server on `10.0.0.10`.

Everything runs inside Docker Desktop — no extra VMs or software on the host.

---

## 0. Requirements

- **Docker Desktop** (Windows or macOS) with the Linux engine running.
- A **bash** terminal: **Git Bash**, **WSL2**, or Linux/macOS. The `.sh` scripts use **LF** line endings (see `.gitattributes`).
- The `docker compose` command (included with Docker Desktop v2).

> You do not need dnsmasq, iptables, or Python installed on the host: everything runs inside the images.

> **Why `ready.sh` is mandatory after every fresh start:** `docker compose down` + `up -d` recreates the containers. Docker then gives `dhcp-client` the IPAM address `192.168.100.2` with gateway `192.168.100.254`, and the restarted router has a new MAC address (stale ARP entry). `ready.sh` flushes both, waits for dnsmasq and the WAN server, requests a fresh DHCP lease, and verifies the gateway is `192.168.100.1`. Without it, `curl` will hang and NAT counters stay at zero.

---

## 1. Project structure

```text
dhcp-nat-demo/
├── docker-compose.yml        # networks, IPs, capabilities, sysctl
├── README.md                 # this quick-start guide
├── EXPLICATION.md            # detailed theory and study notes (in English)
├── .gitattributes            # keeps *.sh in LF
├── router/                   # DHCP (dnsmasq) + NAT (iptables)
│   ├── Dockerfile
│   ├── dnsmasq.conf
│   └── entrypoint.sh
├── dhcp-client/              # udhcpc, tcpdump, curl, iproute2, ping
│   ├── Dockerfile
│   └── entrypoint.sh
├── wan-server/               # Python HTTP server returning the source IP
│   ├── Dockerfile
│   └── server.py
├── scripts/
│   ├── demo_dhcp.sh
│   ├── demo_nat.sh
│   └── ready.sh
├── powershell/
│   └── commands.md       # copy-paste command sheet for the live demo
└── simulation/
    ├── simulation.cpp
    └── README.md
```

**Network topology:**

```text
 dhcp-client                 router-nat-dhcp                 wan-server
192.168.100.x  --- lan_net --- .1 (LAN) | .2 (WAN) --- wan_net --- 10.0.0.10:8000
  (DHCP)         192.168.100.0/24        10.0.0.0/24        (simulated Internet)
```

---

## 2. Build and start

From the `dhcp-nat-demo` folder:

```bash
docker compose config      # 1) validate YAML syntax
docker compose build       # 2) build the three images
docker compose up -d       # 3) create networks and containers
docker compose ps          # 4) confirm all three are "Up"
bash scripts/ready.sh      # 5) ALWAYS do this after a fresh start / restart
```

Quick check that the router already has NAT:

```bash
docker compose exec router-nat-dhcp iptables -t nat -L POSTROUTING -n -v
docker compose logs router-nat-dhcp
```

---

## 3. Live demo (two commands)

```bash
bash scripts/demo_dhcp.sh
bash scripts/demo_nat.sh
```

### What `demo_dhcp.sh` shows

- The initial IP assigned by Docker **IPAM** (not DHCP).
- How that IP is dropped and `udhcpc` starts the **DORA** exchange.
- The decoded `tcpdump` capture: **DISCOVER → OFFER → REQUEST → ACK**.
- The final IP and default route learned from the DHCP server.
- `dnsmasq` logs on the router (the server side of DORA).

To open the capture in Wireshark:

```bash
docker compose cp dhcp-client:/tmp/dora.pcap ./dora.pcap
```

### What `demo_nat.sh` shows

- The `curl http://10.0.0.10:8000/` request made from the private LAN.
- The JSON reply from the WAN server containing the **translated source IP** (`10.0.0.2`).
- The `pkts/bytes` counters of `iptables -t nat -L POSTROUTING -n -v` (they increase with each request).
- The WAN server's `/var/log/requests.log`.
- A `ping` from the private network to the "public" one.

---

## 4. PowerShell-only alternative (no bash)

On Windows, if you prefer not to use Git Bash/WSL, run the same steps manually:

```powershell
docker compose exec dhcp-client ip -4 addr show dev eth0
docker compose exec dhcp-client sh -c 'ip addr flush dev eth0; udhcpc -i eth0 -n -q -t 5 -T 2'
docker compose exec dhcp-client ip route
docker compose exec dhcp-client curl -sS http://10.0.0.10:8000/
docker compose exec router-nat-dhcp iptables -t nat -L POSTROUTING -n -v
docker compose exec wan-server cat /var/log/requests.log
```

For the DORA capture in PowerShell, open a second terminal and leave `tcpdump` running on the client *before* requesting the IP:

```powershell
docker compose exec dhcp-client tcpdump -i eth0 -nn -vv "port 67 or port 68"
```

### Plain `docker run` (no Compose)

Compose is recommended, but plain Docker works if you create things **in this order**:

```powershell
docker network create --driver bridge --subnet 192.168.100.0/24 --gateway 192.168.100.254 lan_net
docker network create --driver bridge --subnet 10.0.0.0/24 --gateway 10.0.0.1 wan_net

# Router first: it must own 192.168.100.1, then add its WAN interface.
docker run -d --name router-nat-dhcp --hostname router --cap-add NET_ADMIN --cap-add NET_RAW --sysctl net.ipv4.ip_forward=1 --network lan_net --ip 192.168.100.1 dhcp-nat-demo-router-nat-dhcp
docker network connect --ip 10.0.0.2 wan_net router-nat-dhcp

# Client with an EXPLICIT .2 -- otherwise Docker gives it .1 and the router cannot start.
docker run -d --name dhcp-client --hostname dhcp-client --cap-add NET_RAW --cap-add NET_ADMIN --network lan_net --ip 192.168.100.2 dhcp-nat-demo-dhcp-client

docker run -d --name wan-server --hostname wan-server --network wan_net --ip 10.0.0.10 dhcp-nat-demo-wan-server
```

Then use `docker exec <name> ...` instead of `docker compose exec <service> ...`.

Cleanup: `docker rm -f router-nat-dhcp dhcp-client wan-server` then `docker network rm lan_net wan_net`.

> Common pitfall: Docker assigns the first free address (`.1`) to the first container on a network. If `dhcp-client` is created before the router, it takes `.1` and the router fails with "Address already in use". The entrypoint now waits up to 30 seconds for the second network, but the IP conflict must still be avoided by using explicit IPs as shown above.

---

## 5. Cleanup

```bash
docker compose down           # stop and remove containers and networks
docker compose down --rmi all # also remove the built images
```

---

## 6. Quick troubleshooting

| Symptom | Likely cause | Check |
|---|---|---|
| No DORA appears | Client still has its Docker IPAM address | `docker compose exec dhcp-client ip addr flush dev eth0` |
| `curl` times out / ping loses 100% | Client still has Docker's IPAM gateway `192.168.100.254` **or** a stale ARP entry for `192.168.100.1` after a container restart | `docker compose exec dhcp-client ip route` — must show `default via 192.168.100.1`; then run `docker compose exec dhcp-client sh -c 'ip addr flush dev eth0; ip neigh flush dev eth0; udhcpc -i eth0 -n -q'` |
| `curl` fails | IP forwarding disabled | `docker compose exec router-nat-dhcp cat /proc/sys/net/ipv4/ip_forward` (must be `1`) |
| WAN sees `192.168.100.x` | MASQUERADE rule missing | `docker compose exec router-nat-dhcp iptables -t nat -L POSTROUTING -n -v` |
| `bash: $'\r': command not found` | Script has CRLF endings | Clone with `.gitattributes` or run `dos2unix scripts/*.sh` |
| `permission denied` running a script | Missing execute bit | Use `bash scripts/demo_dhcp.sh` (or `chmod +x scripts/*.sh`) |

The full explanation of **how** and **why** this works is in [`EXPLICATION.md`](EXPLICATION.md).
