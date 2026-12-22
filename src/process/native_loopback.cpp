#include <memory/criticalsection.h>
#include <process/native_events.h>
#include <process/native_file_endpoint.h>
#include <process/native_loopback.h>
#include <process/native_shared_memory.h>

using namespace gtos::memory;
using namespace gtos::process;

namespace {
    const uint32_t FirstEphemeralPort = 49152;
    const uint32_t LastPort = 65535;
    const uint32_t BufferBytes = GTOS_LOOPBACK_TRANSFER_LIMIT;
    const uint32_t LastHandle = 0x7fffffffU;
    const uint32_t KernelResourceOwner = 0xffffffffU;

    template<class Request>
    int32_t ReadRequest(ProcessAddressSpace& space, uint32_t address,
                        uint32_t bytes, Request& request) {
        if (bytes != sizeof(request)) return GTOS_LOOPBACK_ERR_INVALID;
        if (!space.CopyFromUser(&request, address, bytes)) return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
        return request.version == GTOS_LOOPBACK_ABI_VERSION ? 0 : GTOS_LOOPBACK_ERR_UNAVAILABLE;
    }

    uint32_t Min(uint32_t a, uint32_t b) { return a < b ? a : b; }
}

NativeLoopback::NativeLoopback()
    : sockets(legacySockets), receive(legacyReceive), socketLimit(MaximumSockets), nextHandle(1),
      nextPort(FirstEphemeralPort), events(nullptr), sharedMemory(nullptr), files(nullptr) {
    for (uint32_t i = 0; i < socketLimit; ++i) sockets[i].state = Free;
}

bool NativeLoopback::EnableBrowserProfile(BrowserStorage& storage) {
    InterruptGuard guard;
    if (sockets != legacySockets || nextHandle != 1) return false;
    sockets = storage.sockets;
    receive = storage.receive;
    socketLimit = BrowserMaximumSockets;
    for (uint32_t i = 0; i < socketLimit; ++i) sockets[i].state = Free;
    return true;
}

bool NativeLoopback::AttachEvents(NativeEvents& service) {
    InterruptGuard guard;
    if (events || nextHandle != 1) return false;
    events = &service;
    return true;
}

bool NativeLoopback::AttachSharedMemory(NativeSharedMemory& service) {
    InterruptGuard guard;
    if (sharedMemory || nextHandle != 1) return false;
    sharedMemory = &service;
    return true;
}

bool NativeLoopback::AttachFiles(NativeFileEndpoint& service) {
    InterruptGuard guard;
    if (files || nextHandle != 1) return false;
    files = &service;
    return true;
}

NativeLoopback::Socket* NativeLoopback::Find(uint32_t owner, uint32_t handle) {
    if (!handle) return nullptr;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state != Free && socket.state != Pending &&
            socket.owner == owner && socket.handle == handle) return &socket;
    }
    return nullptr;
}

NativeLoopback::Socket* NativeLoopback::FindListener(uint32_t port) {
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state == Listening && socket.localPort == port) return &socket;
    }
    return nullptr;
}

bool NativeLoopback::PortInUse(uint32_t port) const {
    for (uint32_t i = 0; i < socketLimit; ++i) {
        const Socket& socket = sockets[i];
        if (socket.state != Free && socket.localPort == port) return true;
    }
    return false;
}

uint32_t NativeLoopback::FindEphemeralPort() const {
    uint32_t candidate = nextPort;
    for (uint32_t i = 0; i <= socketLimit; ++i) {
        if (!PortInUse(candidate)) return candidate;
        candidate = candidate == LastPort ? FirstEphemeralPort : candidate + 1;
    }
    return 0;
}

void NativeLoopback::Initialize(Socket& socket, uint32_t owner, State state) {
    socket.state = state;
    socket.owner = owner;
    socket.handle = nextHandle++;
    socket.peer = socket.listener = socket.backlog = 0;
    socket.localPort = socket.peerPort = socket.begin = socket.queued = 0;
    socket.writeClosed = false;
    socket.readWatch = socket.writeWatch = socket.grantWatch = {};
    socket.grantBegin = socket.grants = 0;
}

NativeLoopback::Socket* NativeLoopback::Allocate(uint32_t owner, State state) {
    if (nextHandle > LastHandle) return nullptr;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state != Free) continue;
        Initialize(socket, owner, state);
        return &socket;
    }
    return nullptr;
}

bool NativeLoopback::CreatePair(uint32_t firstOwner, uint32_t secondOwner, Pair& result) {
    InterruptGuard guard;
    result = {};
    if (!firstOwner || !secondOwner || firstOwner == secondOwner)
        return false;
    return AllocatePrivatePair(firstOwner, secondOwner, result);
}

bool NativeLoopback::AllocatePrivatePair(uint32_t firstOwner, uint32_t secondOwner, Pair& result) {
    if (nextHandle >= LastHandle) return false;
    Socket* first = nullptr;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state != Free) continue;
        if (!first) { first = &socket; continue; }
        Initialize(*first, firstOwner, Connected);
        Initialize(socket, secondOwner, Connected);
        first->peer = Link(socket);
        socket.peer = Link(*first);
        result = {first->handle, socket.handle};
        return true;
    }
    return false;
}

void NativeLoopback::CloseForOwner(uint32_t owner, uint32_t handle) {
    InterruptGuard guard;
    if (Socket* socket = Find(owner, handle)) Release(*socket);
}

uint32_t NativeLoopback::Link(const Socket& socket) const {
    return static_cast<uint32_t>(&socket - sockets) + 1;
}

NativeLoopback::Socket* NativeLoopback::Get(uint32_t link) {
    return link ? &sockets[link - 1] : nullptr;
}

void NativeLoopback::Release(Socket& socket) {
    if (socket.state == Listening) {
        const uint32_t listener = Link(socket);
        for (uint32_t i = 0; i < socketLimit; ++i) {
            Socket& pending = sockets[i];
            if (pending.state != Pending || pending.listener != listener) continue;
            if (Socket* peer = Get(pending.peer)) {
                peer->peer = 0;
                UpdateWatches(*peer);
            }
            pending.state = Free;
        }
    }
    if (Socket* peer = Get(socket.peer)) {
        peer->peer = 0;
        UpdateWatches(*peer);
    }
    Watch* watches[] = {&socket.readWatch, &socket.writeWatch, &socket.grantWatch};
    for (Watch* watch : watches) {
        if (!watch->handle) continue;
        SetWatch(*watch, true);
        events->Close(KernelResourceOwner, watch->handle);
        *watch = {};
    }
    for (uint32_t i = 0; i < socket.grants; ++i) {
        const GtosLoopbackGrant& grant = socket.grantQueue[(socket.grantBegin + i) % GTOS_LOOPBACK_SHARED_LIMIT];
        if (grant.kind == GTOS_LOOPBACK_GRANT_SHARED) {
            sharedMemory->CloseForOwner(KernelResourceOwner, grant.handle);
        } else if (grant.kind == GTOS_LOOPBACK_GRANT_FILE) {
            files->CloseHandle(KernelResourceOwner, grant.handle);
        } else if (Socket* dropped = Find(KernelResourceOwner, grant.handle)) {
            Release(*dropped);
        }
    }
    socket.state = Free;
}

uint32_t NativeLoopback::ConnectedReady(Socket& socket) {
    Socket* peer = Get(socket.peer);
    uint32_t ready = socket.queued ? GTOS_LOOPBACK_READABLE : 0;
    if (!peer || peer->writeClosed) ready |= GTOS_LOOPBACK_END_OF_STREAM;
    if (!peer) ready |= GTOS_LOOPBACK_PEER_CLOSED;
    if (peer && !socket.writeClosed && peer->queued < BufferBytes) ready |= GTOS_LOOPBACK_WRITABLE;
    if (socket.grants) ready |= GTOS_LOOPBACK_SHARED_READY;
    return ready;
}

void NativeLoopback::SetWatch(Watch& watch, bool signalled) {
    if (!watch.handle || watch.signalled == signalled) return;
    watch.signalled = signalled;
    if (signalled) events->Set(KernelResourceOwner, watch.handle);
    else events->Reset(KernelResourceOwner, watch.handle);
}

void NativeLoopback::UpdateWatches(Socket& socket) {
    if (!socket.readWatch.handle && !socket.writeWatch.handle && !socket.grantWatch.handle) return;
    const uint32_t ready = ConnectedReady(socket);
    SetWatch(socket.readWatch, ready &
        (GTOS_LOOPBACK_READABLE | GTOS_LOOPBACK_END_OF_STREAM | GTOS_LOOPBACK_SHARED_READY));
    SetWatch(socket.writeWatch, socket.writeClosed ||
        (ready & (GTOS_LOOPBACK_WRITABLE | GTOS_LOOPBACK_PEER_CLOSED)));
    const Socket* peer = Get(socket.peer);
    SetWatch(socket.grantWatch, !peer || socket.writeClosed ||
        (peer->owner != KernelResourceOwner && peer->grants < GTOS_LOOPBACK_SHARED_LIMIT));
}

int32_t NativeLoopback::WatchStream(Socket& socket, uint32_t operation) {
    if (!events) return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    if (socket.state != Connected) return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
    const bool grants = operation == GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT;
    if (grants && !sharedMemory && !files) return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    if (grants && (socket.localPort || socket.peerPort)) return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
    Watch& watch = grants ? socket.grantWatch :
        operation == GTOS_SYS_LOOPBACK_READ_EVENT ? socket.readWatch : socket.writeWatch;
    const bool create = !watch.handle;
    if (create) {
        const int32_t handle = events->CreateForOwner(KernelResourceOwner, GTOS_EVENT_MANUAL_RESET);
        if (handle <= 0) return GTOS_LOOPBACK_ERR_LIMIT;
        watch.handle = static_cast<uint32_t>(handle);
    }
    const int32_t copy = events->DuplicateForOwner(KernelResourceOwner, watch.handle,
        socket.owner, GTOS_EVENT_RIGHT_WAIT);
    if (copy <= 0) {
        if (create) {
            events->Close(KernelResourceOwner, watch.handle);
            watch = {};
        }
        return GTOS_LOOPBACK_ERR_LIMIT;
    }
    UpdateWatches(socket);
    return copy;
}

int32_t NativeLoopback::SendGrant(Socket& socket, uint32_t handle, uint32_t kind) {
    if (kind == GTOS_LOOPBACK_GRANT_SHARED && !sharedMemory) return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    if (kind == GTOS_LOOPBACK_GRANT_FILE && !files) return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    if (socket.state != Connected || socket.localPort || socket.peerPort)
        return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
    Socket* peer = Get(socket.peer);
    if (!peer || socket.writeClosed) return GTOS_LOOPBACK_ERR_BROKEN_PIPE;
    if (peer->owner == KernelResourceOwner || peer->grants == GTOS_LOOPBACK_SHARED_LIMIT)
        return GTOS_LOOPBACK_ERR_AGAIN;
    if (kind == GTOS_LOOPBACK_GRANT_STREAM) {
        Socket* endpoint = Find(socket.owner, handle);
        if (!endpoint) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        if (endpoint == &socket || endpoint == peer || endpoint->state != Connected ||
            endpoint->localPort || endpoint->peerPort || endpoint->grants ||
            endpoint->readWatch.handle || endpoint->writeWatch.handle || endpoint->grantWatch.handle)
            return GTOS_LOOPBACK_ERR_INVALID;
        endpoint->owner = KernelResourceOwner;
        if (Socket* directPeer = Get(endpoint->peer)) UpdateWatches(*directPeer);
    } else if (kind == GTOS_LOOPBACK_GRANT_FILE) {
        const int32_t moved = files->MoveRegularHandle(socket.owner, handle, KernelResourceOwner);
        if (moved <= 0) return moved;
    } else {
        const int32_t duplicate = sharedMemory->DuplicateForOwner(socket.owner, handle, KernelResourceOwner);
        if (duplicate <= 0) return duplicate;
        handle = static_cast<uint32_t>(duplicate);
    }
    const uint32_t last = (peer->grantBegin + peer->grants) % GTOS_LOOPBACK_SHARED_LIMIT;
    peer->grantQueue[last] = {kind, handle};
    ++peer->grants;
    UpdateWatches(socket);
    UpdateWatches(*peer);
    return 0;
}

int32_t NativeLoopback::TakeGrant(Socket& socket, GtosLoopbackGrant& grant, bool sharedOnly) {
    if (sharedOnly && !sharedMemory) return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    if (socket.state != Connected || socket.localPort || socket.peerPort)
        return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
    if (!socket.grants) {
        const Socket* peer = Get(socket.peer);
        return !peer || peer->writeClosed ? 0 : GTOS_LOOPBACK_ERR_AGAIN;
    }
    grant = socket.grantQueue[socket.grantBegin];
    if (sharedOnly && grant.kind != GTOS_LOOPBACK_GRANT_SHARED) return GTOS_LOOPBACK_ERR_INVALID;
    if (grant.kind == GTOS_LOOPBACK_GRANT_STREAM) {
        Socket* endpoint = Find(KernelResourceOwner, grant.handle);
        if (!endpoint) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        endpoint->owner = socket.owner;
        if (Socket* directPeer = Get(endpoint->peer)) UpdateWatches(*directPeer);
    } else if (grant.kind == GTOS_LOOPBACK_GRANT_FILE) {
        const int32_t moved = files->MoveRegularHandle(KernelResourceOwner, grant.handle, socket.owner);
        if (moved <= 0) return moved;
    } else {
        const int32_t handle = sharedMemory->MoveForOwner(KernelResourceOwner, grant.handle, socket.owner);
        if (handle <= 0) return handle;
        grant.handle = static_cast<uint32_t>(handle);
    }
    socket.grantBegin = (socket.grantBegin + 1) % GTOS_LOOPBACK_SHARED_LIMIT;
    --socket.grants;
    UpdateWatches(socket);
    if (Socket* peer = Get(socket.peer)) UpdateWatches(*peer);
    return static_cast<int32_t>(grant.handle);
}

int32_t NativeLoopback::Bind(Socket& socket, uint32_t port) {
    if (socket.state != Unbound || port > LastPort) return GTOS_LOOPBACK_ERR_INVALID;
    if (port && PortInUse(port)) return GTOS_LOOPBACK_ERR_ADDRESS_IN_USE;
    if (!port) {
        port = FindEphemeralPort();
        if (!port) return GTOS_LOOPBACK_ERR_LIMIT;
        nextPort = port == LastPort ? FirstEphemeralPort : port + 1;
    }
    socket.localPort = port;
    socket.state = Bound;
    return 0;
}

int32_t NativeLoopback::Listen(Socket& socket, uint32_t backlog) {
    static_assert(GTOS_LOOPBACK_BACKLOG_LIMIT <= MaximumSockets);
    if (socket.state != Bound || !backlog || backlog > GTOS_LOOPBACK_BACKLOG_LIMIT)
        return GTOS_LOOPBACK_ERR_INVALID;
    socket.backlog = backlog;
    socket.state = Listening;
    return 0;
}

int32_t NativeLoopback::Connect(Socket& sender, uint32_t port) {
    if ((sender.state != Unbound && sender.state != Bound) || !port || port > LastPort)
        return GTOS_LOOPBACK_ERR_INVALID;
    Socket* listener = FindListener(port);
    if (!listener) return GTOS_LOOPBACK_ERR_REFUSED;
    const uint32_t listenerLink = Link(*listener);
    uint32_t pending = 0;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        const Socket& socket = sockets[i];
        if (socket.state == Pending && socket.listener == listenerLink) ++pending;
    }
    if (pending >= listener->backlog) return GTOS_LOOPBACK_ERR_REFUSED;
    const uint32_t localPort = sender.localPort ? sender.localPort : FindEphemeralPort();
    if (!localPort) return GTOS_LOOPBACK_ERR_LIMIT;
    Socket* peer = Allocate(listener->owner, Pending);
    if (!peer) return GTOS_LOOPBACK_ERR_LIMIT;
    if (!sender.localPort) nextPort = localPort == LastPort ? FirstEphemeralPort : localPort + 1;
    sender.state = Connected;
    sender.localPort = localPort;
    sender.peerPort = port;
    sender.peer = Link(*peer);
    peer->localPort = port;
    peer->peerPort = localPort;
    peer->peer = Link(sender);
    peer->listener = listenerLink;
    return 0;
}

int32_t NativeLoopback::Accept(Socket& listener) {
    if (listener.state != Listening) return GTOS_LOOPBACK_ERR_INVALID;
    const uint32_t link = Link(listener);
    Socket* oldest = nullptr;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state == Pending && socket.listener == link &&
            (!oldest || socket.handle < oldest->handle)) oldest = &socket;
    }
    if (!oldest) return GTOS_LOOPBACK_ERR_AGAIN;
    oldest->state = Connected;
    oldest->listener = 0;
    return static_cast<int32_t>(oldest->handle);
}

int32_t NativeLoopback::Transfer(Socket& socket, ProcessAddressSpace& space,
    const GtosLoopbackTransferRequest& request, bool reading) {
    if (socket.state != Connected) return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
    if (!request.bytes) return 0;
    if (request.bytes > BufferBytes) return GTOS_LOOPBACK_ERR_INVALID;
    // Check the full request even if the ring can transfer only a prefix.
    if (!space.CheckCopyRange(request.buffer, request.bytes, reading))
        return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
    Socket* peer = Get(socket.peer);
    if (reading) {
        const uint32_t count = Min(request.bytes, socket.queued);
        if (!count) return !peer || peer->writeClosed ? 0 : GTOS_LOOPBACK_ERR_AGAIN;
        const ReceiveBuffer& buffer = receive[Link(socket) - 1];
        for (uint32_t i = 0; i < count; ++i)
            bounce[i] = buffer[(socket.begin + i) % BufferBytes];
        if (!space.Buffer(reinterpret_cast<uint32_t>(bounce), count, false))
            return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
        space.WriteCheckedUserBytes(request.buffer, bounce, count);
        socket.begin = (socket.begin + count) % BufferBytes;
        socket.queued -= count;
        UpdateWatches(socket);
        if (peer) UpdateWatches(*peer);
        return static_cast<int32_t>(count);
    }
    if (!peer || socket.writeClosed) return GTOS_LOOPBACK_ERR_BROKEN_PIPE;
    const uint32_t count = Min(request.bytes, BufferBytes - peer->queued);
    if (!count) return GTOS_LOOPBACK_ERR_AGAIN;
    if (!space.Buffer(reinterpret_cast<uint32_t>(bounce), count, true))
        return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
    space.ReadCheckedUserBytes(bounce, request.buffer, count);
    ReceiveBuffer& buffer = receive[Link(*peer) - 1];
    for (uint32_t i = 0; i < count; ++i)
        buffer[(peer->begin + peer->queued + i) % BufferBytes] = bounce[i];
    peer->queued += count;
    UpdateWatches(socket);
    UpdateWatches(*peer);
    return static_cast<int32_t>(count);
}

int32_t NativeLoopback::Info(Socket& socket, ProcessAddressSpace& space, uint32_t output) {
    GtosLoopbackInfo info{socket.localPort, socket.peerPort, 0};
    if (socket.state == Listening) {
        const uint32_t link = Link(socket);
        for (uint32_t i = 0; i < socketLimit; ++i) {
            const Socket& pending = sockets[i];
            if (pending.state == Pending && pending.listener == link) {
                info.ready |= GTOS_LOOPBACK_ACCEPTABLE;
                break;
            }
        }
    } else if (socket.state == Connected) {
        info.ready = ConnectedReady(socket);
    }
    return space.CopyToUserWithCheckedLayout(output, &info, sizeof(info)) ? 0 : GTOS_LOOPBACK_ERR_BAD_ADDRESS;
}

int32_t NativeLoopback::Call(uint32_t owner, ProcessAddressSpace& space,
    uint32_t operation, uint32_t address, uint32_t bytes) {
    InterruptGuard guard;
    if (!owner || owner == KernelResourceOwner) return GTOS_LOOPBACK_ERR_INVALID;
    // ReadRequest audits the layout. The BSP owns mapping changes, and no
    // path between that copy and the payload checks below edits mappings
    // or releases this guard. Each user range and kernel buffer is separate.
    switch (operation) {
    case GTOS_SYS_LOOPBACK_PAIR: {
        GtosLoopbackPairRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        GtosLoopbackPair result;
        if (!space.CheckCopyRange(request.result_va, sizeof(result), true) ||
            !space.Buffer(reinterpret_cast<uint32_t>(&result), sizeof(result), false))
            return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
        Pair pair;
        if (!AllocatePrivatePair(owner, owner, pair)) return GTOS_LOOPBACK_ERR_LIMIT;
        result = {pair.first, pair.second};
        space.WriteCheckedUserBytes(request.result_va, &result, sizeof(result));
        return 0;
    }
    case GTOS_SYS_LOOPBACK_RECEIVE_GRANT: {
        GtosLoopbackOptionRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        if (!socket) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        GtosLoopbackGrant grant;
        if (!space.CheckCopyRange(request.value, sizeof(grant), true) ||
            !space.Buffer(reinterpret_cast<uint32_t>(&grant), sizeof(grant), false))
            return GTOS_LOOPBACK_ERR_BAD_ADDRESS;
        const int32_t handle = TakeGrant(*socket, grant, false);
        if (handle <= 0) return handle;
        space.WriteCheckedUserBytes(request.value, &grant, sizeof(grant));
        return 1;
    }
    case GTOS_SYS_LOOPBACK_BIND:
    case GTOS_SYS_LOOPBACK_LISTEN:
    case GTOS_SYS_LOOPBACK_CONNECT:
    case GTOS_SYS_LOOPBACK_INFO: {
        GtosLoopbackOptionRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        if (!socket) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        if (operation == GTOS_SYS_LOOPBACK_BIND) return Bind(*socket, request.value);
        if (operation == GTOS_SYS_LOOPBACK_LISTEN) return Listen(*socket, request.value);
        if (operation == GTOS_SYS_LOOPBACK_CONNECT) return Connect(*socket, request.value);
        return Info(*socket, space, request.value);
    }
    case GTOS_SYS_LOOPBACK_READ:
    case GTOS_SYS_LOOPBACK_WRITE: {
        GtosLoopbackTransferRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        if (!socket) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        return Transfer(*socket, space, request, operation == GTOS_SYS_LOOPBACK_READ);
    }
    case GTOS_SYS_LOOPBACK_SHARED_SEND: {
        GtosLoopbackSharedRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        return socket ? SendGrant(*socket, request.shared_handle, GTOS_LOOPBACK_GRANT_SHARED)
            : GTOS_LOOPBACK_ERR_BAD_HANDLE;
    }
    case GTOS_SYS_LOOPBACK_STREAM_SEND: {
        GtosLoopbackStreamRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        return socket ? SendGrant(*socket, request.endpoint, GTOS_LOOPBACK_GRANT_STREAM)
            : GTOS_LOOPBACK_ERR_BAD_HANDLE;
    }
    case GTOS_SYS_LOOPBACK_FILE_SEND: {
        GtosLoopbackFileRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        Socket* socket = Find(owner, request.handle);
        return socket ? SendGrant(*socket, request.file, GTOS_LOOPBACK_GRANT_FILE)
            : GTOS_LOOPBACK_ERR_BAD_HANDLE;
    }
    case GTOS_SYS_LOOPBACK_OPEN:
    case GTOS_SYS_LOOPBACK_ACCEPT:
    case GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE:
    case GTOS_SYS_LOOPBACK_CLOSE:
    case GTOS_SYS_LOOPBACK_READ_EVENT:
    case GTOS_SYS_LOOPBACK_WRITE_EVENT:
    case GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT:
    case GTOS_SYS_LOOPBACK_SHARED_TAKE: {
        GtosLoopbackControlRequest request;
        const int32_t error = ReadRequest(space, address, bytes, request);
        if (error) return error;
        if (operation == GTOS_SYS_LOOPBACK_OPEN) {
            if (request.handle) return GTOS_LOOPBACK_ERR_INVALID;
            Socket* socket = Allocate(owner, Unbound);
            return socket ? static_cast<int32_t>(socket->handle) : GTOS_LOOPBACK_ERR_LIMIT;
        }
        Socket* socket = Find(owner, request.handle);
        if (!socket) return GTOS_LOOPBACK_ERR_BAD_HANDLE;
        if (operation == GTOS_SYS_LOOPBACK_ACCEPT) return Accept(*socket);
        if (operation == GTOS_SYS_LOOPBACK_SHARED_TAKE) {
            GtosLoopbackGrant grant;
            return TakeGrant(*socket, grant, true);
        }
        if (operation == GTOS_SYS_LOOPBACK_READ_EVENT || operation == GTOS_SYS_LOOPBACK_WRITE_EVENT ||
            operation == GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT) return WatchStream(*socket, operation);
        if (operation == GTOS_SYS_LOOPBACK_SHUTDOWN_WRITE) {
            if (socket->state != Connected) return GTOS_LOOPBACK_ERR_NOT_CONNECTED;
            socket->writeClosed = true;
            UpdateWatches(*socket);
            if (Socket* peer = Get(socket->peer)) UpdateWatches(*peer);
        } else {
            Release(*socket);
        }
        return 0;
    }
    default:
        return GTOS_LOOPBACK_ERR_UNAVAILABLE;
    }
}

void NativeLoopback::ReclaimOwner(uint32_t owner) {
    InterruptGuard guard;
    for (uint32_t i = 0; i < socketLimit; ++i) {
        Socket& socket = sockets[i];
        if (socket.state != Free && socket.owner == owner) Release(socket);
    }
}
