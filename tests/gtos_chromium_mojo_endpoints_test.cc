#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <process/content_launch_abi.h>
#include <process/loopback_abi.h>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/process/process.h"
#include "base/task/single_thread_task_executor.h"
#include "base/threading/platform_thread.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "mojo/core/embedder/embedder.h"
#include "mojo/core/embedder/scoped_ipc_support.h"
#include "mojo/public/cpp/platform/platform_channel.h"
#include "mojo/public/cpp/system/invitation.h"
#include "mojo/public/cpp/system/message_pipe.h"
#include "mojo/public/cpp/system/platform_handle.h"
#include "mojo/public/cpp/system/wait.h"

namespace {
constexpr std::string_view kPipeName = "gtos-direct-endpoint";
constexpr std::array<unsigned char, 5> kRequest{0x27, 0, 0x52, 0x33, 0xff};
constexpr std::array<unsigned char, 3> kReply{0x41, 0x32, 0x17};

void Say(std::string_view text) {
  unsigned operation = 0x4701;
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(text.data()), "c"(text.size()) : "cc", "memory");
}

bool WriteProfile(const base::FilePath& profile) {
  const auto preferences = profile.AppendASCII("Default").AppendASCII("Preferences");
  if (!base::CreateDirectory(preferences.DirName())) {
    Say("GTOS CHROMIUM PROFILE PROBE DIRECTORY FAILED\n");
    return false;
  }
  constexpr std::string_view original = "{\"gtos_profile_probe\":1}\n";
  constexpr std::string_view updated = "{\"gtos_profile_probe\":2}\n";
  const std::array files{profile.AppendASCII("Local State"), preferences};
  for (const auto& file : files) {
    std::string readback;
    if (base::PathExists(file) ||
        !base::ImportantFileWriter::WriteFileAtomically(file, original) ||
        !base::ImportantFileWriter::WriteFileAtomically(file, updated) ||
        !base::ReadFileToString(file, &readback) || readback != updated) {
      Say("GTOS CHROMIUM PROFILE PROBE REPLACEMENT FAILED\n");
      return false;
    }
  }
  const auto outside = profile.DirName().AppendASCII(".gtos-profile-outside");
  if (base::ImportantFileWriter::WriteFileAtomically(outside, updated) ||
      base::PathExists(outside)) {
    Say("GTOS CHROMIUM PROFILE PROBE OUTSIDE WRITE FAILED\n");
    return false;
  }
  Say("GTOS CHROMIUM PROFILE PROBE PASS\n");
  return true;
}

template <typename Request>
int Call(unsigned operation, const Request& request) {
  asm volatile("int $0x80" : "+a"(operation)
               : "b"(&request), "c"(sizeof(request)) : "cc", "memory");
  return static_cast<int>(operation);
}

struct Peer {
  base::Process process;
  mojo::ScopedMessagePipeHandle pipe;
};

template <size_t Size>
bool Launch(const char (&arguments)[Size], Peer& peer) {
  const int ticket = Call(GTOS_SYS_CONTENT_LAUNCH, GtosContentLaunchRequest{
      GTOS_CONTENT_LAUNCH_ABI_VERSION, 2,
      reinterpret_cast<unsigned>(arguments), Size});
  if (ticket <= 0) return false;
  GtosContentLaunchResult child{};
  const GtosContentLaunchResultRequest request{GTOS_CONTENT_LAUNCH_ABI_VERSION,
      static_cast<unsigned>(ticket), reinterpret_cast<unsigned>(&child), sizeof(child)};
  const auto deadline = base::TimeTicks::Now() + base::Seconds(25);
  int status;
  while ((status = Call(GTOS_SYS_CONTENT_LAUNCH_RESULT, request)) ==
         GTOS_CONTENT_LAUNCH_ERR_PENDING && base::TimeTicks::Now() < deadline) {
    base::PlatformThread::Sleep(base::Milliseconds(10));
  }
  if (status || child.status || !child.channel || !child.process_id) return false;
  peer.process = base::Process(static_cast<base::ProcessHandle>(child.process_id));
  mojo::OutgoingInvitation invitation;
  peer.pipe = invitation.AttachMessagePipe(kPipeName);
  mojo::PlatformChannelEndpoint bootstrap{mojo::PlatformHandle(mojo::ScopedGtosStream(child.channel))};
  mojo::OutgoingInvitation::Send(std::move(invitation), peer.process.Handle(), std::move(bootstrap));
  return peer.pipe.is_valid();
}

bool Deliver(Peer& child, mojo::PlatformChannelEndpoint endpoint) {
  auto token = mojo::WrapPlatformHandle(endpoint.TakePlatformHandle());
  if (!token.is_valid()) return false;
  const unsigned char marker = 0x91;
  const MojoHandle handle = token.release().value();
  return mojo::WriteMessageRaw(child.pipe.get(), &marker, 1, &handle, 1,
                               MOJO_WRITE_MESSAGE_FLAG_NONE) == MOJO_RESULT_OK;
}

int Parent() {
  Peer sender, receiver;
  if (!Launch("--type=renderer\0--gtos-direct-role=sender", sender) ||
      !Launch("--type=renderer\0--gtos-direct-role=receiver", receiver) ||
      sender.process.Pid() == receiver.process.Pid()) return 41;
  mojo::PlatformChannel direct;
  if (!Deliver(sender, direct.TakeLocalEndpoint()) ||
      !Deliver(receiver, direct.TakeRemoteEndpoint())) return 42;
  int sender_exit = -1, receiver_exit = -1;
  if (!sender.process.WaitForExitWithTimeout(base::Seconds(25), &sender_exit) ||
      !receiver.process.WaitForExitWithTimeout(base::Seconds(25), &receiver_exit) ||
      sender_exit || receiver_exit) return 43;
  Say("GTOS MOJO DIRECT ENDPOINT DELIVERY PASS\n");
  return 0;
}

template <typename Data>
bool Send(const mojo::ScopedGtosStream& stream, const Data& data) {
  return Call(GTOS_SYS_LOOPBACK_WRITE, GtosLoopbackTransferRequest{GTOS_LOOPBACK_ABI_VERSION,
      stream.get(), reinterpret_cast<unsigned>(data.data()), data.size()}) ==
      static_cast<int>(data.size());
}

template <typename Data>
bool Read(const mojo::ScopedGtosStream& stream, const Data& expected) {
  Data data{};
  const GtosLoopbackTransferRequest request{GTOS_LOOPBACK_ABI_VERSION, stream.get(),
      reinterpret_cast<unsigned>(data.data()), data.size()};
  const auto deadline = base::TimeTicks::Now() + base::Seconds(25);
  int count;
  while ((count = Call(GTOS_SYS_LOOPBACK_READ, request)) == GTOS_LOOPBACK_ERR_AGAIN &&
         base::TimeTicks::Now() < deadline) {
    base::PlatformThread::Sleep(base::Milliseconds(10));
  }
  return count == static_cast<int>(data.size()) && data == expected;
}

int Child(const base::CommandLine& command) {
  auto bootstrap = mojo::PlatformChannel::RecoverPassedEndpointFromCommandLine(command);
  if (!bootstrap.is_valid()) return 51;
  auto invitation = mojo::IncomingInvitation::Accept(std::move(bootstrap));
  auto pipe = invitation.ExtractMessagePipe(kPipeName);
  std::vector<uint8_t> marker;
  std::vector<mojo::ScopedHandle> handles;
  if (!pipe.is_valid() || mojo::Wait(pipe.get(), MOJO_HANDLE_SIGNAL_READABLE) != MOJO_RESULT_OK ||
      mojo::ReadMessageRaw(pipe.get(), &marker, &handles, MOJO_READ_MESSAGE_FLAG_NONE) != MOJO_RESULT_OK ||
      marker.size() != 1 || marker.front() != 0x91 || handles.size() != 1) return 52;
  auto stream = mojo::UnwrapPlatformHandle(std::move(handles.front())).TakeGtosStream();
  if (!stream.is_valid()) return 53;
  const auto role = command.GetSwitchValueASCII("gtos-direct-role");
  if (role == "sender" && Send(stream, kRequest) && Read(stream, kReply)) {
    Say("GTOS MOJO DIRECT SENDER PASS\n");
    return 0;
  }
  if (role == "receiver" && Read(stream, kRequest) && Send(stream, kReply)) {
    Say("GTOS MOJO DIRECT RECEIVER PASS\n");
    return 0;
  }
  return 54;
}
}  // namespace

extern "C" int ChromeMain(int argc, const char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  const auto& command = *base::CommandLine::ForCurrentProcess();
  const bool child = command.GetSwitchValueASCII("type") == "renderer";
  if (!child && command.HasSwitch("disable-background-networking")) {
    const auto urls = command.GetArgs();
    if (command.HasSwitch("single-process") || urls.size() != 1 ||
        urls.front() != "file:///content/index.html" ||
        command.GetSwitchValueASCII("user-data-dir") != "/content/chromium-profile") {
      Say("GTOS MOJO LOCAL HOME ARGUMENTS REJECT\n");
      return 12;
    }
    Say("GTOS MOJO LOCAL HOME ARGUMENTS PASS\n");
    if (!WriteProfile(command.GetSwitchValuePath("user-data-dir"))) return 13;
  }
  mojo::core::Configuration configuration;
  configuration.is_broker_process = !child;
  configuration.force_direct_shared_memory_allocation = true;
  mojo::core::Init(configuration);
  base::SingleThreadTaskExecutor main_executor;
  base::Thread io("MojoIPC");
  if (!io.StartWithOptions(base::Thread::Options(base::MessagePumpType::IO, 0))) {
    return 11;
  }
  int result;
  {
    mojo::core::ScopedIPCSupport support(io.task_runner(), mojo::core::ScopedIPCSupport::ShutdownPolicy::CLEAN);
    result = child ? Child(command) : Parent();
  }
  io.Stop();
  mojo::core::ShutDown();
  return result;
}
