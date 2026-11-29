/*
 * dhcp_nat_simulation.cpp
 *
 * A pure C++ simulation of the Docker project "dhcp-nat-demo".
 * It reproduces, with ordinary structs and std::cout, exactly the same
 * logic demonstrated by the containers:
 *
 *   1. DHCP DORA  -> DISCOVER / OFFER / REQUEST / ACK
 *   2. NAT        -> MASQUERADE on the router + reverse conntrack lookup
 *
 * No sockets and no external libraries are used: it is a teaching model,
 * so it also compiles on Windows (MinGW / MSYS2 / WSL / MSVC).
 *
 * Compile:  g++ -std=c++17 -Wall -Wextra -pedantic simulation.cpp -o simulation
 * Run:      ./simulation            (all output at once)
 *           ./simulation --step     (pause before each step, for a live class)
 */

#include <cstdint>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::string LAN_NET = "192.168.100.0/24";
const std::string WAN_NET = "10.0.0.0/24";
const std::string ROUTER_LAN_IP = "192.168.100.1";
const std::string ROUTER_WAN_IP = "10.0.0.2";
const std::string WAN_SERVER_IP = "10.0.0.10";

// ---------------------------------------------------------------------------
// Packet model
// ---------------------------------------------------------------------------

enum class DhcpType { None, Discover, Offer, Request, Ack };

const char* dhcpName(DhcpType type) {
    switch (type) {
        case DhcpType::Discover: return "DISCOVER";
        case DhcpType::Offer:    return "OFFER";
        case DhcpType::Request:  return "REQUEST";
        case DhcpType::Ack:      return "ACK";
        default:                 return "-";
    }
}

struct Packet {
    std::string srcIp = "0.0.0.0";
    std::string dstIp = "255.255.255.255";
    std::uint16_t srcPort = 0;
    std::uint16_t dstPort = 0;
    std::string protocol = "DHCP";
    DhcpType dhcp = DhcpType::None;
    std::uint32_t xid = 0;
    std::string clientMac;
    std::string yiaddr;       // "your IP address" in Offer / ACK
    std::string requestedIp;  // option 50 in Request
    std::string serverId;     // option 54
    std::string note;
    std::uint32_t bytes = 60;
};

void printPacket(const std::string& label, const Packet& packet) {
    std::cout << "  " << label << ":\n"
              << "    " << packet.srcIp << ':' << packet.srcPort
              << "  ->  " << packet.dstIp << ':' << packet.dstPort
              << "   [" << packet.protocol << "]\n";
    if (packet.dhcp != DhcpType::None) {
        std::cout << "    DHCP message : " << dhcpName(packet.dhcp) << '\n';
    }
    if (!packet.yiaddr.empty()) {
        std::cout << "    yiaddr       : " << packet.yiaddr << '\n';
    }
    if (!packet.requestedIp.empty()) {
        std::cout << "    requested IP : " << packet.requestedIp << '\n';
    }
    if (!packet.serverId.empty()) {
        std::cout << "    server ID    : " << packet.serverId << '\n';
    }
    if (!packet.note.empty()) {
        std::cout << "    " << packet.note << '\n';
    }
}

void section(const std::string& title) {
    std::cout << "\n===== " << title << " =====\n";
}

void pause(bool stepMode) {
    if (!stepMode) return;
    std::cout << "  [Press Enter to continue]";
    std::cin.get();
}

// ---------------------------------------------------------------------------
// DHCP server (dnsmasq in the router container)
// ---------------------------------------------------------------------------

class DhcpServer {
public:
    std::optional<Packet> handle(const Packet& request) {
        if (request.dhcp == DhcpType::Discover) {
            const std::string offered = allocate(request.clientMac);
            std::cout << "  [dnsmasq] DISCOVER from MAC " << request.clientMac
                      << " (xid=" << request.xid << ")\n";
            std::cout << "  [dnsmasq] OFFER " << offered << " from pool "
                      << firstAddress_ << "-" << lastAddress_
                      << " (lease " << leaseSeconds_ << "s)\n";

            Packet offer;
            offer.srcIp = ROUTER_LAN_IP;
            offer.srcPort = 67;
            offer.dstIp = "255.255.255.255";
            offer.dstPort = 68;
            offer.dhcp = DhcpType::Offer;
            offer.xid = request.xid;
            offer.yiaddr = offered;
            offer.serverId = ROUTER_LAN_IP;
            offer.note = "options: mask 255.255.255.0, lease 43200s, server-ID 192.168.100.1";
            return offer;
        }

        if (request.dhcp == DhcpType::Request) {
            std::cout << "  [dnsmasq] REQUEST for " << request.requestedIp
                      << " from server " << request.serverId << '\n';
            std::cout << "  [dnsmasq] Lease committed, sending ACK\n";

            Packet ack;
            ack.srcIp = ROUTER_LAN_IP;
            ack.srcPort = 67;
            ack.dstIp = "255.255.255.255";
            ack.dstPort = 68;
            ack.dhcp = DhcpType::Ack;
            ack.xid = request.xid;
            ack.yiaddr = request.requestedIp;
            ack.serverId = ROUTER_LAN_IP;
            ack.note = "option 3 (router/gateway) = 192.168.100.1";
            return ack;
        }
        return std::nullopt;
    }

private:
    std::string allocate(const std::string& mac) {
        const auto existing = leases_.find(mac);
        if (existing != leases_.end()) return existing->second;  // renew

        const std::string address =
            "192.168.100." + std::to_string(nextAddress_++);
        if (nextAddress_ > lastAddress_) nextAddress_ = firstAddress_;
        leases_[mac] = address;
        return address;
    }

    int firstAddress_ = 10;
    int lastAddress_ = 50;
    int nextAddress_ = 10;
    int leaseSeconds_ = 43200;  // 12 hours, same as dnsmasq.conf
    std::map<std::string, std::string> leases_;
};

// ---------------------------------------------------------------------------
// DHCP client (udhcpc in dhcp-client)
// ---------------------------------------------------------------------------

class Client {
public:
    explicit Client(std::string mac) : mac_(std::move(mac)) {}

    Packet discover() {
        xid_ = 0x1234ABCDu;
        Packet packet;
        packet.srcIp = "0.0.0.0";  // no address yet -> broadcast
        packet.srcPort = 68;
        packet.dstIp = "255.255.255.255";
        packet.dstPort = 67;
        packet.dhcp = DhcpType::Discover;
        packet.xid = xid_;
        packet.clientMac = mac_;
        packet.note = "broadcast: \"is there a DHCP server?\"";
        return packet;
    }

    void receive(const Packet& packet) {
        if (packet.dhcp == DhcpType::Offer) {
            offeredIp_ = packet.yiaddr;
            serverId_ = packet.serverId;
            std::cout << "  [udhcpc] Offer received: " << offeredIp_
                      << " from " << serverId_ << '\n';
        } else if (packet.dhcp == DhcpType::Ack) {
            ip_ = packet.yiaddr;
            gateway_ = packet.serverId;
            std::cout << "  [udhcpc] ACK received: configured " << ip_
                      << ", gateway " << gateway_ << '\n';
        }
    }

    Packet request() const {
        Packet packet;
        packet.srcIp = "0.0.0.0";
        packet.srcPort = 68;
        packet.dstIp = "255.255.255.255";
        packet.dstPort = 67;
        packet.dhcp = DhcpType::Request;
        packet.xid = xid_;
        packet.clientMac = mac_;
        packet.requestedIp = offeredIp_;
        packet.serverId = serverId_;
        packet.note = "broadcast so every DHCP server hears the choice";
        return packet;
    }

    Packet httpRequest(std::uint16_t sourcePort) const {
        Packet packet;
        packet.srcIp = ip_;
        packet.srcPort = sourcePort;
        packet.dstIp = WAN_SERVER_IP;
        packet.dstPort = 8000;
        packet.protocol = "HTTP GET";
        packet.note = "GET / -> default route via " + gateway_;
        return packet;
    }

    const std::string& ip() const { return ip_; }
    const std::string& gateway() const { return gateway_; }

private:
    std::string mac_;
    std::uint32_t xid_ = 0;
    std::string offeredIp_;
    std::string serverId_;
    std::string ip_ = "0.0.0.0";
    std::string gateway_;
};

// ---------------------------------------------------------------------------
// NAT router (iptables MASQUERADE + conntrack)
// ---------------------------------------------------------------------------

struct NatEntry {
    std::string privateIp;
    std::uint16_t privatePort = 0;
    std::string wanIp;
    std::uint16_t wanPort = 0;
};

class NatRouter {
public:
    Packet translateOutgoing(const Packet& incoming) {
        // A new connection creates a conntrack/NAT entry.
        const NatEntry entry{incoming.srcIp, incoming.srcPort,
                             ROUTER_WAN_IP, nextWanPort_++};
        byWanPort_[entry.wanPort] = entry;

        Packet outgoing = incoming;
        outgoing.srcIp = entry.wanIp;
        outgoing.srcPort = entry.wanPort;
        outgoing.note = "source rewritten by MASQUERADE (private -> public)";

        ++masqueradePackets_;
        masqueradeBytes_ += incoming.bytes;

        std::cout << "  [iptables POSTROUTING] MASQUERADE " << incoming.srcIp
                  << ':' << incoming.srcPort << " -> " << outgoing.srcIp
                  << ':' << outgoing.srcPort << " (out eth1)\n";
        return outgoing;
    }

    std::optional<Packet> translateIncoming(const Packet& incoming) {
        const auto found = byWanPort_.find(incoming.dstPort);
        if (found == byWanPort_.end()) {
            std::cout << "  [router] No NAT entry for port " << incoming.dstPort
                      << " -> packet dropped\n";
            return std::nullopt;
        }
        const NatEntry& entry = found->second;
        Packet outgoing = incoming;
        outgoing.dstIp = entry.privateIp;
        outgoing.dstPort = entry.privatePort;
        outgoing.note = "destination restored by conntrack (public -> private)";
        std::cout << "  [conntrack] reverse " << incoming.dstIp
                  << ':' << incoming.dstPort << " -> " << outgoing.dstIp
                  << ':' << outgoing.dstPort << '\n';
        return outgoing;
    }

    void printNatTable() const {
        std::cout << "  Chain POSTROUTING (policy ACCEPT)\n"
                  << "   pkts bytes target     prot opt in     out     source"
                     "               destination\n"
                  << "  " << masqueradePackets_ << "   " << masqueradeBytes_
                  << " MASQUERADE  all  --  *      eth1    "
                     "0.0.0.0/0            0.0.0.0/0\n";
        std::cout << "  Active conntrack entries:\n";
        for (const auto& item : byWanPort_) {
            const NatEntry& entry = item.second;
            std::cout << "    " << entry.privateIp << ':' << entry.privatePort
                      << " <-> " << entry.wanIp << ':' << entry.wanPort << '\n';
        }
    }

private:
    std::uint16_t nextWanPort_ = 50000;
    std::map<std::uint16_t, NatEntry> byWanPort_;
    std::uint64_t masqueradePackets_ = 0;
    std::uint64_t masqueradeBytes_ = 0;
};

// ---------------------------------------------------------------------------
// WAN server (server.py)
// ---------------------------------------------------------------------------

class WanServer {
public:
    Packet handle(const Packet& incoming) {
        std::cout << "  [wan-server] SOURCE_IP=" << incoming.srcIp
                  << "  SOURCE_PORT=" << incoming.srcPort << "  GET /\n";

        log_.push_back("SOURCE_IP=" + incoming.srcIp +
                       " | SOURCE_PORT=" + std::to_string(incoming.srcPort) +
                       " | GET / -> replied");

        Packet reply;
        reply.srcIp = WAN_SERVER_IP;
        reply.srcPort = 8000;
        reply.dstIp = incoming.srcIp;
        reply.dstPort = incoming.srcPort;
        reply.protocol = "HTTP 200";
        reply.note = "body: {\"source_ip_seen_by_wan_server\": \"" +
                     incoming.srcIp + "\"}";
        return reply;
    }

    void printLog() const {
        for (const auto& line : log_) std::cout << "    " << line << '\n';
    }

private:
    std::vector<std::string> log_;
};

}  // namespace

int main(int argc, char** argv) {
    const bool stepMode = argc > 1 && std::string(argv[1]) == "--step";

    std::cout << "DHCP + NAT Simulation (C++ mirror of the Docker project)\n"
              << "  LAN : " << LAN_NET << " | WAN : " << WAN_NET << '\n'
              << "  router LAN=" << ROUTER_LAN_IP
              << "  router WAN=" << ROUTER_WAN_IP
              << "  wan-server=" << WAN_SERVER_IP << ":8000\n";

    // ----- Part 1: DHCP DORA ------------------------------------------------
    section("1. DHCP DORA - the client obtains an IP address");
    std::cout << "  Initial state: client has no IP (0.0.0.0), like a freshly"
                 " plugged-in machine.\n";

    DhcpServer dhcpServer;
    Client client("aa:bb:cc:dd:ee:ff");

    // Phase 1: DISCOVER
    section("Phase 1 - DISCOVER (client -> broadcast)");
    const Packet discover = client.discover();
    printPacket("DHCP packet", discover);
    pause(stepMode);

    // Phase 2: OFFER
    section("Phase 2 - OFFER (server -> client)");
    const std::optional<Packet> offer = dhcpServer.handle(discover);
    if (offer) printPacket("DHCP packet", *offer);
    if (offer) client.receive(*offer);
    pause(stepMode);

    // Phase 3: REQUEST
    section("Phase 3 - REQUEST (client -> broadcast)");
    const Packet request = client.request();
    printPacket("DHCP packet", request);
    pause(stepMode);

    // Phase 4: ACK
    section("Phase 4 - ACKNOWLEDGE (server -> client)");
    const std::optional<Packet> ack = dhcpServer.handle(request);
    if (ack) printPacket("DHCP packet", *ack);
    if (ack) client.receive(*ack);
    pause(stepMode);

    std::cout << "\n  Result (like `ip addr` + `ip route` in the container):\n"
              << "    inet " << client.ip() << "/24 dev eth0\n"
              << "    default via " << client.gateway()
              << " dev eth0   <- learned from DHCP option 3\n";

    // ----- Part 2: NAT ------------------------------------------------------
    section("2. NAT - the private client reaches the 'Internet'");

    NatRouter router;
    WanServer wanServer;

    for (std::uint16_t i = 0; i < 2; ++i) {
        const std::uint16_t clientPort =
            static_cast<std::uint16_t>(40000 + i);

        std::cout << "\n  --- Request " << (i + 1) << " ---\n";
        const Packet fromClient = client.httpRequest(clientPort);
        printPacket("Client -> router (LAN)", fromClient);
        pause(stepMode);

        const Packet toWan = router.translateOutgoing(fromClient);
        printPacket("Router -> wan-server (WAN)", toWan);
        pause(stepMode);

        const Packet reply = wanServer.handle(toWan);
        printPacket("wan-server -> router (WAN)", reply);
        pause(stepMode);

        const std::optional<Packet> delivered = router.translateIncoming(reply);
        if (delivered) printPacket("Router -> client (LAN)", *delivered);
        pause(stepMode);
    }

    // ----- Evidence ---------------------------------------------------------
    section("3. Evidence - same output you saw in Docker");
    std::cout << "  Client private IP      : " << client.ip() << '\n'
              << "  IP seen by wan-server  : " << ROUTER_WAN_IP
              << "  (private IP was rewritten)\n\n";

    std::cout << "  iptables -t nat -L POSTROUTING -n -v (simulated):\n";
    router.printNatTable();

    std::cout << "\n  cat /var/log/requests.log (simulated):\n";
    wanServer.printLog();

    std::cout << "\n  Conclusion: RFC 1918 private addresses cannot be routed on"
                 " the public\n  Internet, so the router temporarily substitutes"
                 " its own WAN address (MASQUERADE)\n  and uses conntrack to bring"
                 " the replies back to the correct private host.\n";

    return 0;
}
