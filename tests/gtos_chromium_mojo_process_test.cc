#include <array>
#include <string_view>
#include <utility>
#include <vector>

#include <process/content_launch_abi.h>
#include <process/loopback_abi.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/read_only_shared_memory_region.h"
#include "base/process/process.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/threading/platform_thread.h"
#include "base/threading/thread.h"
#include "base/threading/thread_restrictions.h"
#include "base/time/time.h"
#include "mojo/core/embedder/embedder.h"
#include "mojo/core/embedder/scoped_ipc_support.h"
#include "mojo/public/cpp/platform/platform_channel.h"
#include "mojo/public/cpp/system/invitation.h"
#include "mojo/public/cpp/system/message_pipe.h"
#include "mojo/public/cpp/system/platform_handle.h"
#include "mojo/public/cpp/system/wait.h"

namespace {
// Large inline data used to close the transport at 16 MiB, taking the
// renderer with it. Exercise the real pipe with a non-aligned final read.
constexpr size_t kPayloadBytes = 21 * 1024 * 1024 + 93;
constexpr size_t kSharedBytes = 4096;
constexpr std::string_view kPipeName = "gtos-mojo-test";
constexpr std::array<uint8_t, 5> kReply{0x47, 0, 0x54, 0x4f, 0x53};
constexpr uint8_t kAck = 0xa5;
constexpr uint8_t kHello = 0x52;
constexpr unsigned kGrantBurst = GTOS_LOOPBACK_SHARED_LIMIT + 4;
// Send more than a dispatch budget without waiting between messages.
// Vary alignment and cross the small-frame and native ring sizes.
constexpr std::array<size_t, 12> kMessageSizes{
    1, 13, 127, 231, 382, 445, 497, 512, 513, 1003, 4095, 4097};
constexpr unsigned kRounds = 8;

void Say(std::string_view text) {
  unsigned operation = 0x4701;
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(text.data()), "c"(text.size()) : "cc", "memory");
}

void ReportResult(std::string_view stage, int result) {
  std::array<char, 80> line{};
  constexpr std::string_view kPrefix = "GTOS MOJO ";
  auto out = base::span(line);
  size_t size = 0;
  for (char ch : kPrefix) out[size++] = ch;
  for (char ch : stage) out[size++] = ch;
  out[size++] = ' ';
  constexpr std::string_view kHex = "0123456789abcdef";
  const auto bits = static_cast<unsigned>(result);
  for (int shift = 28; shift >= 0; shift -= 4) {
    out[size++] = kHex[(bits >> shift) & 15];
  }
  out[size++] = '\n';
  Say(std::string_view(line.data(), size));
}

template <typename Request>
int Call(unsigned operation, const Request& request) {
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

uint8_t ByteAt(size_t index) {
  return static_cast<uint8_t>((index * 17) ^ (index >> 7) ^ 0x93);
}

bool Read(mojo::MessagePipeHandle pipe, std::string_view label, std::vector<uint8_t>& payload,
          std::vector<mojo::ScopedHandle>* handles) {
  const auto status = mojo::Wait(pipe, MOJO_HANDLE_SIGNAL_READABLE);
  if (status != MOJO_RESULT_OK) {
    ReportResult(label, status);
    return false;
  }
  const auto read = mojo::ReadMessageRaw(pipe, &payload, handles, MOJO_READ_MESSAGE_FLAG_NONE);
  if (read != MOJO_RESULT_OK) {
    ReportResult(label, read);
    return false;
  }
  return true;
}

bool WriteByte(mojo::MessagePipeHandle pipe, uint8_t byte) {
  return mojo::WriteMessageRaw(pipe, &byte, 1, nullptr, 0, MOJO_WRITE_MESSAGE_FLAG_NONE) ==
      MOJO_RESULT_OK;
}

bool SendSequence(mojo::MessagePipeHandle pipe) {
  size_t sequence = 0;
  for (unsigned i = 0; i < kRounds; ++i) {
    for (size_t size : kMessageSizes) {
      std::vector<uint8_t> payload(size);
      for (auto& byte : payload) {
        byte = ByteAt(sequence++);
      }
      if (mojo::WriteMessageRaw(pipe, payload.data(), size, nullptr, 0,
                                MOJO_WRITE_MESSAGE_FLAG_NONE) != MOJO_RESULT_OK) {
        return false;
      }
    }
  }
  return true;
}

bool ReceiveSequence(mojo::MessagePipeHandle pipe) {
  size_t sequence = 0;
  for (unsigned i = 0; i < kRounds; ++i) {
    for (size_t size : kMessageSizes) {
      std::vector<uint8_t> payload;
      std::vector<mojo::ScopedHandle> handles;
      if (!Read(pipe, "FRAME SEQUENCE", payload, &handles) || !handles.empty() ||
          payload.size() != size) {
        return false;
      }
      for (uint8_t byte : payload) {
        if (byte != ByteAt(sequence++)) {
          return false;
        }
      }
    }
  }
  Say("GTOS MOJO FRAME SEQUENCE PASS\n");
  return true;
}

// Interleave grant-free frames and more than one queue of handles. Send
// the whole burst without waiting for a reply between frames.
bool SendBurst(mojo::MessagePipeHandle pipe) {
  for (unsigned i = 0; i < kGrantBurst; ++i) {
    const uint8_t tag = ByteAt(i);
    if (!WriteByte(pipe, tag)) {
      return false;
    }
    auto memory = base::ReadOnlySharedMemoryRegion::Create(kSharedBytes);
    if (!memory.IsValid()) {
      return false;
    }
    memory.mapping.GetMemoryAsSpan<uint8_t>().front() = tag;
    auto region = mojo::WrapReadOnlySharedMemoryRegion(std::move(memory.region));
    if (!region.is_valid()) {
      return false;
    }
    const MojoHandle capability = region.release().value();
    if (mojo::WriteMessageRaw(pipe, &tag, 1, &capability, 1, MOJO_WRITE_MESSAGE_FLAG_NONE) !=
        MOJO_RESULT_OK) {
      return false;
    }
  }
  return true;
}

bool ReceiveBurst(mojo::MessagePipeHandle pipe) {
  for (unsigned i = 0; i < kGrantBurst; ++i) {
    std::vector<uint8_t> payload;
    std::vector<mojo::ScopedHandle> handles;
    const uint8_t tag = ByteAt(i);
    if (!Read(pipe, "BURST DATA", payload, &handles) || !handles.empty() ||
        payload.size() != 1 || payload.front() != tag ||
        !Read(pipe, "BURST GRANT", payload, &handles) || handles.size() != 1 ||
        payload.size() != 1 || payload.front() != tag) {
      return false;
    }
    auto region = mojo::UnwrapReadOnlySharedMemoryRegion(
        mojo::ScopedSharedBufferHandle::From(std::move(handles.front())));
    auto mapping = region.Map();
    if (!mapping.IsValid() || mapping.size() != kSharedBytes ||
        mapping.GetMemoryAsSpan<const uint8_t>().front() != tag) {
      return false;
    }
  }
  Say("GTOS MOJO INTERLEAVED GRANTS PASS\n");
  return true;
}

int Child(const base::CommandLine& command) {
  auto endpoint = mojo::PlatformChannel::RecoverPassedEndpointFromCommandLine(command);
  if (!endpoint.is_valid() ||
      mojo::PlatformChannel::RecoverPassedEndpointFromCommandLine(command).is_valid()) {
    return 20;
  }
  Say("GTOS MOJO CHILD ACCEPT\n");
  auto invitation = mojo::IncomingInvitation::Accept(std::move(endpoint));
  auto pipe = invitation.ExtractMessagePipe(kPipeName);
  std::vector<uint8_t> payload;
  std::vector<mojo::ScopedHandle> handles;
  if (!pipe.is_valid() || !Read(pipe.get(), "CHILD HELLO", payload, nullptr) ||
      payload.size() != 1 || payload.front() != kHello || !WriteByte(pipe.get(), kAck)) {
    return 27;
  }
  Say("GTOS MOJO CHILD HELLO PASS\n");
  if (!ReceiveSequence(pipe.get()) || !ReceiveBurst(pipe.get())) {
    return 28;
  }
  if (!Read(pipe.get(), "CHILD PAYLOAD", payload, &handles) ||
      payload.size() != kPayloadBytes || handles.size() != 1) {
    return 21;
  }
  const auto bytes = base::span(payload);
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (bytes[i] != ByteAt(i)) {
      Say("GTOS MOJO CHILD REJECT PAYLOAD\n");
      return 22;
    }
  }
  auto region = mojo::UnwrapReadOnlySharedMemoryRegion(
      mojo::ScopedSharedBufferHandle::From(std::move(handles.front())));
  auto mapping = region.Map();
  if (!mapping.IsValid() || mapping.size() != kSharedBytes) {
    return 23;
  }
  const auto memory = mapping.GetMemoryAsSpan<const uint8_t>();
  for (size_t i = 0; i < memory.size(); ++i) {
    if (memory[i] != ByteAt(kPayloadBytes + i)) {
      return 24;
    }
  }
  if (mojo::WriteMessageRaw(pipe.get(), kReply.data(), kReply.size(), nullptr,
                            0, MOJO_WRITE_MESSAGE_FLAG_NONE) != MOJO_RESULT_OK) {
    return 25;
  }
  if (!Read(pipe.get(), "CHILD FINAL ACK", payload, nullptr) ||
      payload.size() != 1 || payload.front() != kAck) {
    return 26;
  }
  Say("GTOS MOJO CHILD SHARED AND PAYLOAD PASS\n");
  ReportResult("PAYLOAD BYTES", kPayloadBytes);
  return 0;
}

int Parent(bool invalid) {
  constexpr char kArguments[] = "--type=renderer";
  const int ticket = Call(GTOS_SYS_CONTENT_LAUNCH, GtosContentLaunchRequest{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, 1,
      reinterpret_cast<unsigned>(kArguments), sizeof(kArguments)});
  if (ticket <= 0) {
    return 30;
  }
  GtosContentLaunchResult child{};
  const GtosContentLaunchResultRequest request{GTOS_CONTENT_LAUNCH_ABI_VERSION,
      static_cast<unsigned>(ticket), reinterpret_cast<unsigned>(&child), sizeof(child)};
  int status = Call(GTOS_SYS_CONTENT_LAUNCH_RESULT, request);
  const auto deadline = base::TimeTicks::Now() + base::Seconds(25);
  while (status == GTOS_CONTENT_LAUNCH_ERR_PENDING && base::TimeTicks::Now() < deadline) {
    base::PlatformThread::Sleep(base::Milliseconds(10));
    status = Call(GTOS_SYS_CONTENT_LAUNCH_RESULT, request);
  }
  if (status || child.status || !child.channel || !child.process_id) {
    return 31;
  }
  base::Process process(static_cast<base::ProcessHandle>(child.process_id));
  mojo::OutgoingInvitation invitation;
  auto pipe = invitation.AttachMessagePipe(kPipeName);
  mojo::PlatformChannelEndpoint endpoint{mojo::PlatformHandle(mojo::ScopedGtosStream(child.channel))};
  Say("GTOS MOJO PARENT SEND INVITATION\n");
  mojo::OutgoingInvitation::Send(std::move(invitation), process.Handle(), std::move(endpoint));
  std::vector<uint8_t> reply;
  if (!WriteByte(pipe.get(), kHello) || !Read(pipe.get(), "PARENT HELLO", reply, nullptr) ||
      reply.size() != 1 || reply.front() != kAck) {
    int child_exit = -1;
    process.WaitForExitWithTimeout(base::Seconds(5), &child_exit);
    ReportResult("CHILD STATUS AT HELLO FAILURE", child_exit);
    return 39;
  }
  Say("GTOS MOJO PARENT HELLO PASS\n");
  if (!SendSequence(pipe.get()) || !SendBurst(pipe.get())) {
    return 40;
  }

  auto memory = base::ReadOnlySharedMemoryRegion::Create(kSharedBytes);
  if (!memory.IsValid()) {
    return 32;
  }
  auto shared = memory.mapping.GetMemoryAsSpan<uint8_t>();
  for (size_t i = 0; i < shared.size(); ++i) {
    shared[i] = ByteAt(kPayloadBytes + i);
  }
  auto region = mojo::WrapReadOnlySharedMemoryRegion(std::move(memory.region));
  if (!region.is_valid()) {
    return 33;
  }
  std::vector<uint8_t> payload(kPayloadBytes);
  auto bytes = base::span(payload);
  for (size_t i = 0; i < bytes.size(); ++i) {
    bytes[i] = ByteAt(i);
  }
  if (invalid) {
    bytes.back() ^= 1;
  }
  const MojoHandle capability = region.release().value();
  if (mojo::WriteMessageRaw(pipe.get(), bytes.data(), bytes.size(),
                            &capability, 1, MOJO_WRITE_MESSAGE_FLAG_NONE) != MOJO_RESULT_OK) {
    return 34;
  }
  int exit = -1;
  if (invalid) {
    if (!process.WaitForExitWithTimeout(base::Seconds(25), &exit) || exit != 22) {
      return 35;
    }
    Say("GTOS MOJO PARENT REJECT CONTROL PASS\n");
    return 0;
  }
  if (!Read(pipe.get(), "PARENT PAYLOAD REPLY", reply, nullptr) ||
      reply != std::vector<uint8_t>(kReply.begin(), kReply.end())) {
    int child_exit = -1;
    process.WaitForExitWithTimeout(base::Seconds(5), &child_exit);
    ReportResult("CHILD STATUS AT PAYLOAD FAILURE", child_exit);
    return 36;
  }
  if (!WriteByte(pipe.get(), kAck)) {
    return 38;
  }
  if (!process.WaitForExitWithTimeout(base::Seconds(25), &exit) || exit != 0) {
    return 37;
  }
  Say("GTOS MOJO PARENT ROUND TRIP PASS\n");
  return 0;
}
}  // namespace

extern "C" int ChromeMain(int argc, const char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  auto& command = *base::CommandLine::ForCurrentProcess();
  const bool child = command.GetSwitchValueASCII("type") == "renderer";
  mojo::core::Configuration configuration;
  configuration.is_broker_process = !child;
  configuration.force_direct_shared_memory_allocation = true;
  mojo::core::Init(configuration);
  base::SingleThreadTaskExecutor main_executor;
  base::Thread io("MojoIPC");
  if (!io.StartWithOptions(base::Thread::Options(base::MessagePumpType::IO, 0))) {
    return 11;
  }
  if (!io.task_runner()->PostTask(FROM_HERE, base::BindOnce([] {
        base::DisallowBaseSyncPrimitives();
        Say("GTOS MOJO IO SYNC WAIT DISALLOWED\n");
      }))) {
    return 12;
  }
  int result;
  {
    mojo::core::ScopedIPCSupport support(
        io.task_runner(), mojo::core::ScopedIPCSupport::ShutdownPolicy::CLEAN);
    result = child ? Child(command) : Parent(command.HasSwitch("gtos-mojo-bad-payload"));
  }
  io.Stop();
  mojo::core::ShutDown();
  ReportResult(child ? "CHILD EXIT" : "PARENT EXIT", result);
  return result;
}
