# PowerShell command sheet

Copy these into Notepad for the live presentation. Docker Desktop must be running.

```powershell
cd C:\Users\becky\OneDrive\Documentos\SO\dhcp-nat-demo

docker compose up -d
bash scripts/ready.sh
docker compose ps

docker compose exec router-nat-dhcp ip -4 addr show
docker compose exec dhcp-client sh -c 'ip -4 addr show dev eth0; ip route'
docker compose logs --tail=12 router-nat-dhcp

docker compose exec dhcp-client curl http://10.0.0.10:8000/
docker compose exec wan-server cat /var/log/requests.log
docker compose exec router-nat-dhcp iptables -t nat -L POSTROUTING -n -v

docker compose exec dhcp-client ping -c 3 -W 1 10.0.0.10
g++ -std=c++17 -Wall -Wextra -pedantic simulation/simulation.cpp -o simulation/simulation.exe
.\simulation\simulation.exe

docker compose down
```

## Two important rules

1. Run `bash scripts/ready.sh` **after every fresh `docker compose up -d`**. It waits for dnsmasq and the WAN server, clears the old IPAM address and stale ARP entry, requests a DHCP lease, and verifies the gateway is `192.168.100.1`. If it prints `READY`, the NAT part will work.
2. Do **not** run `docker compose up -d` again after `ready.sh` — that restarts the containers and resets the lease.

## Fallback if `ready.sh` is unavailable

```powershell
docker compose exec dhcp-client sh -c 'ip addr flush dev eth0; ip neigh flush dev eth0; udhcpc -i eth0 -n -q'
```

## Expected evidence

| Command | What you should see |
|---|---|
| `udhcpc` / `ready.sh` | `lease of 192.168.100.x obtained from 192.168.100.1` |
| `curl` | `"source_ip_seen_by_wan_server": "10.0.0.2"` |
| WAN log | `SOURCE_IP=10.0.0.2` |
| `iptables -t nat -L POSTROUTING -n -v` | `MASQUERADE` counter increases |
| `ping` | 3 transmitted, 3 received, 0% loss |
