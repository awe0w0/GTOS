// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "mojo/core/channel.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <tuple>
#include <utility>
#include <vector>

#include <process/event_abi.h>
#include <process/loopback_abi.h>

#include "base/containers/span.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/lock.h"
#include "base/task/current_thread.h"
#include "base/task/single_thread_task_runner.h"
#include "base/threading/platform_thread.h"
#include "mojo/core/connection_params.h"
#include "mojo/core/ipcz_driver/envelope.h"
#include "mojo/core/platform_handle_in_transit.h"

namespace mojo::core {
namespace {

constexpr size_t kQueueLimit = 32 * 1024 * 1024;
// BigBuffer falls back to inline data above the GTOS shared region limit.
// A single message must fit the same bounded queue as a burst of small ones.
constexpr size_t kFrameLimit = kQueueLimit;
constexpr size_t kReusableBufferLimit = 1024 * 1024;
constexpr size_t kDispatchBudget = 64 * 1024;
constexpr size_t kGrantLimit = GTOS_LOOPBACK_SHARED_LIMIT;
constexpr size_t kSmallFrameBytes = 512;
static_assert(kSmallFrameBytes <= GTOS_LOOPBACK_TRANSFER_LIMIT);

template <class Request>
int NativeCall(unsigned operation, const Request& request) {
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

int StreamControl(unsigned operation, unsigned handle) {
  return NativeCall(operation, GtosLoopbackControlRequest{GTOS_LOOPBACK_ABI_VERSION, handle});
}

int EventControl(unsigned operation, unsigned handle) {
  return NativeCall(operation, GtosEventControlRequest{GTOS_EVENT_ABI_VERSION, handle});
}

struct EventTraits {
  static constexpr unsigned InvalidValue() { return 0; }
  static void Free(unsigned event) { EventControl(GTOS_SYS_EVENT_CLOSE, event); }
};
using ScopedEvent = base::ScopedGeneric<unsigned, EventTraits>;
using SharedHandle = base::subtle::ScopedPlatformSharedMemoryHandle;

ScopedEvent StreamEvent(unsigned operation, unsigned handle) {
  const int result = StreamControl(operation, handle);
  return ScopedEvent(result > 0 ? static_cast<unsigned>(result) : 0);
}

struct FrameHeader {
  uint32_t bytes;
  uint32_t grants;
};
static_assert(sizeof(FrameHeader) == 8);

class ChannelGtos final : public Channel,
                          public base::CurrentThread::DestructionObserver {
 public:
  ChannelGtos(Channel::Delegate* delegate, ConnectionParams parameters, HandlePolicy policy,
              scoped_refptr<base::SingleThreadTaskRunner> runner)
      : Channel(delegate, policy, DispatchBufferPolicy::kUnmanaged),
        stream_(parameters.TakeEndpoint().TakePlatformHandle().TakeGtosStream()),
        runner_(std::move(runner)), self_(this), leak_(parameters.leak_endpoint()) {}

  void Start() override {
    runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::StartOnIO, this));
  }

  void ShutDownImpl() override {
    runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::StopOnIO, this));
  }

  void LeakHandle() override { leak_ = true; }

  void Write(MessagePtr message) override {
    const size_t size = message->data_num_bytes();
    RecordSentMessageMetricsSubsampled(size);
    auto handles = message->TakeHandles();
    if (size > kFrameLimit) {
      LOG(ERROR) << "GTOS Mojo frame exceeds the channel budget: " << size;
    }
    if (!size || size > kFrameLimit || size > message->data_span().size() ||
        handles.size() > kGrantLimit ||
        !std::ranges::all_of(handles, [](const auto& item) {
          const auto& handle = item.handle();
          return handle.is_valid() &&
                 (handle.is_gtos_shared_memory() || handle.is_gtos_stream() ||
                  handle.is_valid_platform_file());
        })) {
      PostFailure(Error::kDisconnected);
      return;
    }
    Outgoing item{{static_cast<uint32_t>(size), static_cast<uint32_t>(handles.size())},
                  std::move(message), {}};
    for (auto& handle : handles) {
      auto platform = handle.TakeHandle();
      if (platform.is_gtos_stream()) {
        item.grants.push_back({{}, platform.TakeGtosStream(), {}});
      } else if (platform.is_valid_platform_file()) {
        item.grants.push_back({{}, {}, platform.TakePlatformFile()});
      } else {
        item.grants.push_back({platform.TakeGtosSharedMemory(), {}, {}});
      }
    }
    bool post = false;
    bool overflow = false;
    {
      base::AutoLock lock(outgoing_lock_);
      if (!accept_writes_) {
        return;
      }
      if (size > kQueueLimit - queued_bytes_) {
        accept_writes_ = false;
        overflow = true;
      } else {
        queued_bytes_ += size;
        outgoing_.push_back(std::move(item));
        post = !write_scheduled_;
        write_scheduled_ = true;
      }
    }
    if (overflow) {
      LOG(ERROR) << "GTOS Mojo outgoing queue exhausted admitting " << size << " bytes";
      PostFailure(Error::kDisconnected);
    } else if (post) {
      runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::DrainWrites, this));
    }
  }

 private:
  enum WaitMask : unsigned { kRead = 1, kWrite = 2, kGrant = 4 };

  class EventWaiter final : public base::RefCountedThreadSafe<EventWaiter>,
                            public base::PlatformThread::Delegate {
   public:
    EventWaiter(ScopedEvent wake, ScopedEvent read, ScopedEvent write,
                ScopedEvent grant,
                scoped_refptr<base::SingleThreadTaskRunner> runner,
                base::WeakPtr<ChannelGtos> channel)
        : wake_(std::move(wake)), read_(std::move(read)),
          write_(std::move(write)), grant_(std::move(grant)),
          runner_(std::move(runner)), channel_(std::move(channel)) {}

    bool Start() {
      AddRef();
      if (base::PlatformThread::CreateNonJoinable(0, this)) {
        return true;
      }
      Release();
      return false;
    }

    void Stop() {
      stopping_.store(true, std::memory_order_release);
      EventControl(GTOS_SYS_EVENT_SET, wake_.get());
    }

    void Arm(unsigned mask) {
      armed_.fetch_or(mask, std::memory_order_release);
      EventControl(GTOS_SYS_EVENT_SET, wake_.get());
    }

   private:
    friend class base::RefCountedThreadSafe<EventWaiter>;
    ~EventWaiter() override = default;

    void ThreadMain() override {
      // Keep the event handles alive through the last native wait. The I/O
      // sequence can close the channel without joining this thread.
      scoped_refptr<EventWaiter> running(this);
      Release();
      while (!stopping_.load(std::memory_order_acquire)) {
        EventControl(GTOS_SYS_EVENT_RESET, wake_.get());
        const unsigned mask = armed_.load(std::memory_order_acquire);
        if (stopping_.load(std::memory_order_acquire)) {
          return;
        }
        std::array<unsigned, 4> handles{wake_.get()};
        std::array<unsigned, 4> kinds{};
        auto handle_span = base::span(handles);
        auto kind_span = base::span(kinds);
        unsigned count = 1;
        for (const auto [kind, handle] :
             std::array<std::pair<unsigned, unsigned>, 3>{{
                 {kRead, read_.get()}, {kWrite, write_.get()},
                 {kGrant, grant_.get()}}}) {
          if (mask & kind) {
            handle_span[count] = handle;
            kind_span[count++] = kind;
          }
        }
        const int ready = NativeCall(
            GTOS_SYS_EVENT_WAIT,
            GtosEventWaitRequest{GTOS_EVENT_ABI_VERSION,
                                 reinterpret_cast<unsigned>(handles.data()),
                                 count, GTOS_EVENT_TIMEOUT_LIMIT});
        if (stopping_.load(std::memory_order_acquire)) {
          return;
        }
        if (ready == GTOS_EVENT_ERR_TIMEOUT) {
          continue;
        }
        if (ready < 0 || static_cast<unsigned>(ready) >= count) {
          LOG(ERROR) << "GTOS Mojo event wait returned " << ready
                     << " for " << count << " handles, armed mask " << mask;
          runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::Fail,
                                                     channel_, Error::kDisconnected));
          return;
        }
        const unsigned kind = kind_span[static_cast<unsigned>(ready)];
        if (kind) {
          armed_.fetch_and(~kind, std::memory_order_release);
          if (!runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::OnReady,
                                                         channel_, kind))) {
            return;
          }
        }
      }
    }

    const ScopedEvent wake_, read_, write_, grant_;
    const scoped_refptr<base::SingleThreadTaskRunner> runner_;
    const base::WeakPtr<ChannelGtos> channel_;
    std::atomic<bool> stopping_{false};
    std::atomic<unsigned> armed_{0};
  };

  struct Grant {
    SharedHandle memory;
    ScopedGtosStream endpoint;
    base::ScopedFD file;
  };

  struct Outgoing {
    FrameHeader header;
    MessagePtr bytes;
    std::vector<Grant> grants;
    size_t offset = 0;
    size_t next_grant = 0;
  };

  ~ChannelGtos() override = default;

  bool GetReadPlatformHandles(const void*, size_t, size_t, const void*, size_t,
                              std::vector<PlatformHandle>*) override {
    return false;
  }

  bool GetReadPlatformHandlesForIpcz(size_t, std::vector<PlatformHandle>&) override {
    return false;
  }

  void StartOnIO() {
    if (stopped_ || started_) {
      return;
    }
    base::CurrentThread::Get()->AddDestructionObserver(this);
    observing_ = true;
    if (!stream_.is_valid()) {
      Fail(Error::kDisconnected);
      return;
    }
    ScopedEvent read = StreamEvent(GTOS_SYS_LOOPBACK_READ_EVENT, stream_.get());
    ScopedEvent write = StreamEvent(GTOS_SYS_LOOPBACK_WRITE_EVENT, stream_.get());
    ScopedEvent grant = StreamEvent(GTOS_SYS_LOOPBACK_SHARED_WRITE_EVENT, stream_.get());
    unsigned wake_handle = 0;
    ScopedEvent wake;
    if (NativeCall(GTOS_SYS_EVENT_CREATE, GtosEventCreateRequest{GTOS_EVENT_ABI_VERSION,
            GTOS_EVENT_MANUAL_RESET, reinterpret_cast<unsigned>(&wake_handle)}) == 0) {
      wake.reset(wake_handle);
    }
    if (!wake.is_valid() || !read.is_valid() || !write.is_valid() || !grant.is_valid()) {
      Fail(Error::kDisconnected);
      return;
    }
    waiter_ = base::MakeRefCounted<EventWaiter>(std::move(wake), std::move(read),
                                               std::move(write), std::move(grant),
                                               runner_, weak_factory_.GetWeakPtr());
    if (!waiter_->Start()) {
      Fail(Error::kDisconnected);
      return;
    }
    started_ = true;
    waiter_->Arm(kRead);
    DrainWrites();
  }

  void StopOnIO() {
    if (std::exchange(stopped_, true)) {
      return;
    }
    if (observing_) {
      base::CurrentThread::Get()->RemoveDestructionObserver(this);
      observing_ = false;
    }
    weak_factory_.InvalidateWeakPtrs();
    if (waiter_) {
      waiter_->Stop();
      waiter_.reset();
    }
    {
      base::AutoLock lock(outgoing_lock_);
      accept_writes_ = false;
      outgoing_.clear();
      queued_bytes_ = 0;
    }
    if (leak_) {
      std::ignore = stream_.release();
    } else {
      stream_.reset();
    }
    received_.clear();
    self_.reset();
  }

  void WillDestroyCurrentMessageLoop() override { StopOnIO(); }

  void OnReady(unsigned kind) {
    if (stopped_) {
      return;
    }
    if (kind == kRead) {
      DrainReads();
    } else {
      DrainWrites();
    }
  }

  void PostFailure(Error error) {
    runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::Fail, this, error));
  }

  void Fail(Error error) {
    if (!stopped_) {
      OnError(error);
      StopOnIO();
    }
  }

  template <class Byte>
  int Transfer(unsigned operation, base::span<Byte> data) {
    const auto bytes = static_cast<unsigned>(std::min<size_t>(data.size(), GTOS_LOOPBACK_TRANSFER_LIMIT));
    return NativeCall(operation, GtosLoopbackTransferRequest{GTOS_LOOPBACK_ABI_VERSION,
        stream_.get(), reinterpret_cast<unsigned>(data.data()), bytes});
  }

  void DrainWrites() {
    if (!started_ || stopped_) {
      return;
    }
    unsigned wait = 0;
    bool failed = false;
    bool more = false;
    {
      base::AutoLock lock(outgoing_lock_);
      size_t total = 0;
      while (!outgoing_.empty() && total < kDispatchBudget) {
        auto& item = outgoing_.front();
        if (item.next_grant < item.grants.size()) {
          auto& grant = base::span(item.grants)[item.next_grant];
          int status;
          if (grant.endpoint.is_valid()) {
            status = NativeCall(GTOS_SYS_LOOPBACK_STREAM_SEND, GtosLoopbackStreamRequest{
                GTOS_LOOPBACK_ABI_VERSION, stream_.get(), grant.endpoint.get()});
          } else if (grant.file.is_valid()) {
            status = NativeCall(GTOS_SYS_LOOPBACK_FILE_SEND, GtosLoopbackFileRequest{
                GTOS_LOOPBACK_ABI_VERSION, stream_.get(), static_cast<unsigned>(grant.file.get())});
          } else {
            status = NativeCall(GTOS_SYS_LOOPBACK_SHARED_SEND, GtosLoopbackSharedRequest{
                GTOS_LOOPBACK_ABI_VERSION, stream_.get(), grant.memory.get()});
          }
          if (status == GTOS_LOOPBACK_ERR_AGAIN) {
            wait = kGrant;
            break;
          }
          if (status) {
            failed = true;
            break;
          }
          // The kernel moves stream and file handles and duplicates shared memory.
          std::ignore = grant.endpoint.release();
          std::ignore = grant.file.release();
          grant.memory.reset();
          ++item.next_grant;
          continue;
        }
        // Send a small frame with one syscall. On a short write the offset
        // still counts wire bytes, even if it falls inside the header.
        const auto header = base::as_byte_span(base::span_from_ref(item.header));
        const auto payload = base::as_byte_span(item.bytes->data_span().first(item.header.bytes));
        std::array<uint8_t, kSmallFrameBytes> frame;
        base::span<const uint8_t> data;
        if (!item.offset && payload.size() <= frame.size() - header.size()) {
          auto packed = base::span(frame).first(header.size() + payload.size());
          packed.first(header.size()).copy_from(header);
          packed.subspan(header.size()).copy_from(payload);
          data = packed;
        } else if (item.offset < header.size()) {
          data = header.subspan(item.offset);
        } else {
          data = payload.subspan(item.offset - header.size());
        }
        const int count = Transfer(GTOS_SYS_LOOPBACK_WRITE, data);
        if (count == GTOS_LOOPBACK_ERR_AGAIN) {
          wait = kWrite;
          break;
        }
        if (count <= 0 || static_cast<size_t>(count) > data.size()) {
          failed = true;
          break;
        }
        item.offset += static_cast<size_t>(count);
        total += static_cast<size_t>(count);
        if (item.offset == sizeof(FrameHeader) + item.header.bytes) {
          queued_bytes_ -= item.header.bytes;
          outgoing_.pop_front();
        }
      }
      more = !outgoing_.empty();
      write_scheduled_ = more;
    }
    if (failed) {
      Fail(Error::kDisconnected);
    } else if (wait) {
      waiter_->Arm(wait);
    } else if (more) {
      runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::DrainWrites, this));
    }
  }

  bool ReceiveGrants() {
    for (unsigned i = 0; i < kGrantLimit; ++i) {
      GtosLoopbackGrant grant{};
      int status = NativeCall(GTOS_SYS_LOOPBACK_RECEIVE_GRANT, GtosLoopbackOptionRequest{
          GTOS_LOOPBACK_ABI_VERSION, stream_.get(), reinterpret_cast<unsigned>(&grant)});
      if (status == GTOS_LOOPBACK_ERR_UNAVAILABLE) {
        const int handle = StreamControl(GTOS_SYS_LOOPBACK_SHARED_TAKE, stream_.get());
        status = handle > 0 ? 1 : handle;
        if (handle > 0)
          grant = {GTOS_LOOPBACK_GRANT_SHARED, static_cast<unsigned>(handle)};
      }
      if (status == 0 || status == GTOS_LOOPBACK_ERR_AGAIN) {
        return true;
      }
      if (status != 1 || !grant.handle) {
        return false;
      }
      PlatformHandle received;
      if (grant.kind == GTOS_LOOPBACK_GRANT_SHARED) {
        received = PlatformHandle(SharedHandle(grant.handle));
      } else if (grant.kind == GTOS_LOOPBACK_GRANT_STREAM) {
        received = PlatformHandle(ScopedGtosStream(grant.handle));
      } else if (grant.kind == GTOS_LOOPBACK_GRANT_FILE) {
        received = PlatformHandle(base::ScopedFD(static_cast<int>(grant.handle)));
      } else {
        return false;
      }
      if (received_.size() >= 4 * kGrantLimit) {
        return false;
      }
      received_.push_back(std::move(received));
    }
    return true;
  }

  bool DispatchFrame() {
    auto bytes = base::span(inbound_);
    if (is_for_ipcz()) {
      if (bytes.size() < Message::kMinIpczHeaderSize) {
        return false;
      }
      const auto& header = *reinterpret_cast<const Message::IpczHeader*>(bytes.data());
      if (header.num_bytes != incoming_.bytes || header.num_handles != incoming_.grants) {
        return false;
      }
    } else {
      if (bytes.size() < sizeof(Message::LegacyHeader)) {
        return false;
      }
      const auto& legacy = *reinterpret_cast<const Message::LegacyHeader*>(bytes.data());
      if (legacy.num_bytes != incoming_.bytes) {
        return false;
      }
      if (legacy.message_type == Message::MessageType::NORMAL_LEGACY) {
        if (legacy.num_handles != incoming_.grants) {
          return false;
        }
      } else {
        if (bytes.size() < sizeof(Message::Header)) {
          return false;
        }
        const auto& header = *reinterpret_cast<const Message::Header*>(bytes.data());
        if (header.num_handles != incoming_.grants) {
          return false;
        }
      }
    }
    std::vector<PlatformHandle> grants;
    for (uint32_t i = 0; i < incoming_.grants; ++i) {
      grants.emplace_back(std::move(received_.front()));
      received_.pop_front();
    }
    size_t consumed = 0;
    return TryDispatchMessage(bytes, std::move(grants), nullptr, &consumed) == DispatchResult::kOK &&
        consumed == bytes.size() && DispatchDelayedMessages();
  }

  int ReadBytes(base::span<uint8_t> data) {
    // One read can contain the header, its payload and part of a later
    // frame. Keep any suffix across dispatches, including budget yields.
    if (read_begin_ == read_end_) {
      if (data.size() >= read_buffer_.size()) {
        return Transfer(GTOS_SYS_LOOPBACK_READ, data);
      }
      const int count = Transfer(GTOS_SYS_LOOPBACK_READ, base::span<uint8_t>(read_buffer_));
      if (count <= 0) {
        return count;
      }
      if (static_cast<size_t>(count) > read_buffer_.size()) {
        return GTOS_LOOPBACK_ERR_INVALID;
      }
      read_begin_ = 0;
      read_end_ = static_cast<size_t>(count);
    }
    const size_t bytes = std::min(data.size(), read_end_ - read_begin_);
    data.first(bytes).copy_from(base::span(read_buffer_).subspan(read_begin_, bytes));
    read_begin_ += bytes;
    return static_cast<int>(bytes);
  }

  void DrainReads() {
    size_t total = 0;
    while (total < kDispatchBudget && !stopped_) {
      auto data = header_received_ < sizeof(FrameHeader)
          ? base::as_writable_byte_span(base::span_from_ref(incoming_)).subspan(header_received_)
          : base::as_writable_byte_span(base::span(inbound_)).subspan(payload_received_);
      if (data.empty()) {
        // The sender queues handles before the frame header. A complete
        // frame without handles never needs to poll the grant queue.
        if (received_.size() < incoming_.grants && !ReceiveGrants()) {
          Fail(Error::kReceivedMalformedData);
          return;
        }
        if (received_.size() < incoming_.grants || !DispatchFrame()) {
          Fail(Error::kReceivedMalformedData);
          return;
        }
        // Don't retain an exceptional inline allocation for the channel's lifetime.
        if (inbound_.capacity() > kReusableBufferLimit) {
          std::vector<char>().swap(inbound_);
        }
        incoming_ = {};
        header_received_ = payload_received_ = 0;
        continue;
      }
      const int count = ReadBytes(data);
      if (count == GTOS_LOOPBACK_ERR_AGAIN) {
        // A grant alone also signals kRead. Drain it before arming so a
        // sender waiting for grant space can finish sending the header.
        if (!ReceiveGrants()) {
          Fail(Error::kReceivedMalformedData);
          return;
        }
        waiter_->Arm(kRead);
        return;
      }
      if (count <= 0 || static_cast<size_t>(count) > data.size()) {
        Fail(Error::kDisconnected);
        return;
      }
      total += static_cast<size_t>(count);
      if (header_received_ < sizeof(FrameHeader)) {
        header_received_ += static_cast<size_t>(count);
        if (header_received_ == sizeof(FrameHeader)) {
          if (!incoming_.bytes || incoming_.bytes > kFrameLimit || incoming_.grants > kGrantLimit) {
            Fail(Error::kReceivedMalformedData);
            return;
          }
          inbound_.resize(incoming_.bytes);
        }
      } else {
        payload_received_ += static_cast<size_t>(count);
      }
    }
    if (!stopped_) {
      runner_->PostTask(FROM_HERE, base::BindOnce(&ChannelGtos::DrainReads, this));
    }
  }

  ScopedGtosStream stream_;
  const scoped_refptr<base::SingleThreadTaskRunner> runner_;
  scoped_refptr<ChannelGtos> self_;
  bool leak_;
  bool observing_ = false;
  bool started_ = false;
  bool stopped_ = false;
  scoped_refptr<EventWaiter> waiter_;

  base::Lock outgoing_lock_;
  std::deque<Outgoing> outgoing_ GUARDED_BY(outgoing_lock_);
  size_t queued_bytes_ GUARDED_BY(outgoing_lock_) = 0;
  bool write_scheduled_ GUARDED_BY(outgoing_lock_) = false;
  bool accept_writes_ GUARDED_BY(outgoing_lock_) = true;

  std::array<uint8_t, kSmallFrameBytes> read_buffer_;
  size_t read_begin_ = 0;
  size_t read_end_ = 0;
  FrameHeader incoming_{};
  size_t header_received_ = 0;
  size_t payload_received_ = 0;
  std::vector<char> inbound_;
  std::deque<PlatformHandle> received_;
  base::WeakPtrFactory<ChannelGtos> weak_factory_{this};
};

}  // namespace

scoped_refptr<Channel> Channel::Create(Delegate* delegate,
                                      ConnectionParams parameters,
                                      HandlePolicy policy,
                                      scoped_refptr<base::SingleThreadTaskRunner> runner) {
  return new ChannelGtos(delegate, std::move(parameters), policy, std::move(runner));
}

}  // namespace mojo::core
