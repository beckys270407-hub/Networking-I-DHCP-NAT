# C++ simulation of the DHCP + NAT demo

`simulation.cpp` is a standalone, dependency-free teaching model of the same
network you built with Docker. It prints the **same evidence** the containers
produce, but using C++ structs instead of real packets.

## Compile

**Windows (Git Bash / MSYS2 / MinGW):**

```bash
cd simulation
g++ -std=c++17 -Wall -Wextra -pedantic simulation.cpp -o simulation.exe
./simulation.exe
```

**WSL / Linux / macOS:**

```bash
cd simulation
g++ -std=c++17 -Wall -Wextra -pedantic simulation.cpp -o simulation
./simulation
```

**MSVC (Developer Command Prompt):**

```powershell
cl /EHsc /std:c++17 simulation.cpp
simulation.exe
```

For a step-by-step presentation, run with `--step`:

```bash
./simulation.exe --step
```

It pauses after each packet so you can explain what is happening.

## What it models

| Docker container / tool | C++ class |
|---|---|
| `dnsmasq` on the router | `DhcpServer` (pool, lease, OFFER/ACK, option 3) |
| `udhcpc` on `dhcp-client` | `Client` (DISCOVER/REQUEST, configure IP + gateway) |
| `iptables` MASQUERADE + conntrack | `NatRouter` (NAT table, packet counters, reverse lookup) |
| `server.py` on `wan-server` | `WanServer` (logs the source IP it sees) |

The program runs two phases:

1. **DORA** — DISCOVER (broadcast from `0.0.0.0`), OFFER (`192.168.100.10`),
   REQUEST, ACK (including the default gateway learned via DHCP option 3).
2. **NAT** — the client sends to `10.0.0.10`; the router rewrites the source
   from `192.168.100.x` to `10.0.0.2`, the server logs `10.0.0.2`, and the
   reply is reverse-translated back to the client.

Finally it prints a simulated `iptables -t nat -L POSTROUTING -n -v` table with
packet/byte counters and the WAN server log — the same three pieces of proof
you collected in PowerShell.

> It is a **model**, not a real network: no sockets and no kernel networking
> are used. This makes it safe and portable, but the Docker demo is the one
> that shows real traffic.
