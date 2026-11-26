#ifndef GTOS_PROCESS_NATIVE_LOOPBACK_H
#define GTOS_PROCESS_NATIVE_LOOPBACK_H

#include <process/native_loopback_endpoint.h>

namespace gtos { namespace process {

class NativeEvents;
class NativeFileEndpoint;
class NativeSharedMemory;

class NativeLoopback final : public NativeLoopbackEndpoint {
    enum State { Free, Unbound, Bound, Listening, Pending, Connected };
    struct Watch { uint32_t handle; bool signalled; };
    struct Socket {
        State state;
        uint32_t owner, handle, peer, listener, backlog;
        uint32_t localPort, peerPort;
        uint32_t begin, queued;
        bool writeClosed;
        Watch readWatch, writeWatch, grantWatch;
        uint32_t grantBegin, grants;
        GtosLoopbackGrant grantQueue[GTOS_LOOPBACK_SHARED_LIMIT];
    };
    using ReceiveBuffer = uint8_t[GTOS_LOOPBACK_TRANSFER_LIMIT];
public:
    static const uint32_t MaximumSockets = 16;
    static const uint32_t BrowserMaximumSockets = 256;
    struct BrowserStorage {
    private:
        friend class NativeLoopback;
        Socket sockets[BrowserMaximumSockets];
        ReceiveBuffer receive[BrowserMaximumSockets];
    };

    NativeLoopback();
    NativeLoopback(const NativeLoopback&) = delete;
    NativeLoopback& operator=(const NativeLoopback&) = delete;
    // Backing storage must live for the lifetime of the endpoint.
    bool EnableBrowserProfile(BrowserStorage& storage);
    bool AttachEvents(NativeEvents& events);
    bool AttachSharedMemory(NativeSharedMemory& memory);
    bool AttachFiles(NativeFileEndpoint& files);
    bool CreatePair(uint32_t firstOwner, uint32_t secondOwner, Pair& result) override;
    void CloseForOwner(uint32_t owner, uint32_t handle) override;
    int32_t Call(uint32_t owner, memory::ProcessAddressSpace& space,
        uint32_t operation, uint32_t address, uint32_t bytes) override;
    void ReclaimOwner(uint32_t owner) override;
private:
    Socket legacySockets[MaximumSockets];
    ReceiveBuffer legacyReceive[MaximumSockets];
    Socket* sockets;
    ReceiveBuffer* receive;
    uint32_t socketLimit;
    uint32_t nextHandle, nextPort;
    uint8_t bounce[GTOS_LOOPBACK_TRANSFER_LIMIT];
    NativeEvents* events;
    NativeSharedMemory* sharedMemory;
    NativeFileEndpoint* files;

    Socket* Find(uint32_t owner, uint32_t handle);
    Socket* FindListener(uint32_t port);
    bool PortInUse(uint32_t port) const;
    uint32_t FindEphemeralPort() const;
    void Initialize(Socket& socket, uint32_t owner, State state);
    Socket* Allocate(uint32_t owner, State state);
    bool AllocatePrivatePair(uint32_t firstOwner, uint32_t secondOwner, Pair& result);
    void Release(Socket& socket);
    uint32_t Link(const Socket& socket) const;
    Socket* Get(uint32_t link);
    uint32_t ConnectedReady(Socket& socket);
    void UpdateWatches(Socket& socket);
    void SetWatch(Watch& watch, bool signalled);
    int32_t WatchStream(Socket& socket, uint32_t operation);
    int32_t SendGrant(Socket& socket, uint32_t handle, uint32_t kind);
    int32_t TakeGrant(Socket& socket, GtosLoopbackGrant& grant, bool sharedOnly);
    int32_t Bind(Socket& socket, uint32_t port);
    int32_t Listen(Socket& socket, uint32_t backlog);
    int32_t Connect(Socket& sender, uint32_t port);
    int32_t Accept(Socket& listener);
    int32_t Transfer(Socket& socket, memory::ProcessAddressSpace& space,
        const GtosLoopbackTransferRequest& request, bool reading);
    int32_t Info(Socket& socket, memory::ProcessAddressSpace& space, uint32_t output);
};

} }

#endif
