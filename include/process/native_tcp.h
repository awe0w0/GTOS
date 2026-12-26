#ifndef GTOS_PROCESS_NATIVE_TCP_H
#define GTOS_PROCESS_NATIVE_TCP_H

#include <multitasking.h>
#include <net/tcp_client.h>
#include <process/native_tcp_endpoint.h>

namespace gtos { namespace process {

// One local address and one permitted peer per endpoint. Fresh ports are
// preferred, then closed ports in release order. Live ports are never queued.
class TcpSourcePorts {
public:
    static const uint32_t First = 49152;
    static const uint32_t Count = 65536 - First;
    uint16_t Next(uint32_t ticks) const;
    void Commit();
    void Release(uint16_t port, uint32_t ticks);

private:
    uint32_t fresh = First, head = 0, closed = 0;
    uint16_t ports[Count];
    uint32_t released[Count];
};

class NativeTcp final : public NativeTcpEndpoint {
public:
    NativeTcp(net::TcpClient& client, TaskManager& tasks, uint32_t localAddress,
              uint32_t peerAddress, uint16_t peerPort, uint32_t sequenceSeed);
    int32_t Call(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t operation, uint32_t address, uint32_t bytes) override;
    void ReclaimOwner(uint32_t owner) override;
    uint32_t OpenedSockets() const { return opened; }
    unsigned PeakSockets() const { return peak; }
    uint32_t ConnectionLimits() const { return limits; }
    unsigned ActiveSockets() const;

private:
    struct Socket {
        uint32_t owner;
        int handle;
        uint16_t port;
    };
    net::TcpClient& client;
    TaskManager& tasks;
    const uint32_t localAddress, peerAddress;
    const uint16_t peerPort;
    Socket sockets[net::TcpClient::MaximumConnections];
    TcpSourcePorts ports;
    uint32_t sequence, opened, limits;
    unsigned peak;
    uint8_t bounce[GTOS_TCP_TRANSFER_LIMIT];

    template<class Request>
    static bool Snapshot(memory::ProcessAddressSpace& space, uint32_t address, Request& request);
    Socket* Find(uint32_t owner, uint32_t handle);
    int32_t Connect(uint32_t owner, const GtosTcpConnectRequest& request);
    void Release(Socket& socket);
};

} }

#endif
