#include "core/process.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif
#endif

namespace simrun {

#ifdef _WIN32

namespace {
struct Handle {
  HANDLE h = nullptr;
  Handle() = default;
  explicit Handle(HANDLE handle) : h(handle) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { close(); }
  void close() {
    if (h) CloseHandle(h);
    h = nullptr;
  }
};
}  // namespace

static void check(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(std::format("{} failed (Windows error {})", what, GetLastError()));
}

// Quotes one argument so the child sees exactly the same text (the rules of CommandLineToArgvW).
static std::string quote(const std::string& arg) {
  std::string out = "\"";
  std::size_t slashes = 0;
  for (const char c : arg) {
    if (c == '\\') {
      ++slashes;
      continue;
    }
    out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, '\\');
  return out + "\"";
}

ChildResult run_child(const std::vector<std::string>& args, double timeout_s, std::int64_t max_memory_mb) {
  ChildResult result;

  // The job object carries the memory limit, and kills the child if this program is killed.
  Handle job(CreateJobObjectA(nullptr, nullptr));
  Handle port(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1));
  check(job.h && port.h, "CreateJobObject");
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
  if (max_memory_mb > 0) {
    limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    limits.ProcessMemoryLimit = static_cast<SIZE_T>(max_memory_mb) << 20;
  }
  check(SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits), "SetInformationJobObject");
  JOBOBJECT_ASSOCIATE_COMPLETION_PORT link{job.h, port.h};
  check(SetInformationJobObject(job.h, JobObjectAssociateCompletionPortInformation, &link, sizeof link), "SetInformationJobObject");

  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  Handle read_end, write_end;
  check(CreatePipe(&read_end.h, &write_end.h, &inherit, 0), "CreatePipe");
  SetHandleInformation(read_end.h, HANDLE_FLAG_INHERIT, 0);
  Handle no_input(CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));

  STARTUPINFOA startup{};
  startup.cb = sizeof startup;
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = no_input.h;
  startup.hStdOutput = write_end.h;
  startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);

  std::string command;
  for (const auto& arg : args) command += (command.empty() ? "" : " ") + quote(arg);
  PROCESS_INFORMATION info{};
  check(CreateProcessA(args[0].c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &startup, &info),
        "CreateProcess");
  Handle process(info.hProcess), thread(info.hThread);
  if (!AssignProcessToJobObject(job.h, process.h)) {
    TerminateProcess(process.h, 1);
    check(false, "AssignProcessToJobObject");
  }
  ResumeThread(thread.h);
  write_end.close();

  std::jthread reader([&] {
    char buffer[65536];
    DWORD got = 0;
    while (ReadFile(read_end.h, buffer, sizeof buffer, &got, nullptr) && got) result.output.append(buffer, got);
  });

  const DWORD wait_ms = static_cast<DWORD>(std::min(timeout_s * 1000.0, 4e9));
  if (WaitForSingleObject(process.h, wait_ms) == WAIT_TIMEOUT) {
    result.timed_out = true;
    TerminateJobObject(job.h, 1);
    WaitForSingleObject(process.h, INFINITE);
  }
  reader.join();

  DWORD code = 0;
  GetExitCodeProcess(process.h, &code);
  result.exit_code = static_cast<int>(code);
  if (code >= 0xC0000000u) {
    const char* meaning = code == 0xC0000005u ? " (access violation)" : code == 0xC00000FDu ? " (stack overflow)" : "";
    result.crash = std::format("Windows error 0x{:08X}{}", code, meaning);
  }

  DWORD message = 0;
  ULONG_PTR key = 0;
  LPOVERLAPPED detail = nullptr;
  while (GetQueuedCompletionStatus(port.h, &message, &key, &detail, 0))
    if (message == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT) result.hit_memory_limit = true;
  return result;
}

std::string own_path() {
  std::string path(32768, '\0');
  path.resize(GetModuleFileNameA(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path;
}

int process_id() { return static_cast<int>(GetCurrentProcessId()); }

void prepare_process() {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  _setmode(_fileno(stdout), _O_BINARY);
}

#else

ChildResult run_child(const std::vector<std::string>& args, double timeout_s, std::int64_t max_memory_mb) {
  using Clock = std::chrono::steady_clock;
  ChildResult result;
  std::vector<char*> argv;
  for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
  argv.push_back(nullptr);

  int ends[2];
  if (pipe(ends) != 0) throw std::runtime_error("pipe failed");
  fcntl(ends[0], F_SETFD, FD_CLOEXEC);
  const pid_t child = fork();
  if (child < 0) throw std::runtime_error("fork failed");
  if (child == 0) {
#ifndef __APPLE__
    prctl(PR_SET_PDEATHSIG, SIGKILL);  // do not outlive the parent
#endif
    dup2(ends[1], STDOUT_FILENO);
    close(ends[1]);
    const int no_input = open("/dev/null", O_RDONLY);
    dup2(no_input, STDIN_FILENO);
#ifndef SIMRUN_SANITIZE  // the sanitizer itself reserves terabytes, so it cannot start under a limit
    if (max_memory_mb > 0) {
      // RLIMIT_DATA counts memory that is really usable, not address space set aside by threads.
      const rlimit limit{static_cast<rlim_t>(max_memory_mb) << 20, static_cast<rlim_t>(max_memory_mb) << 20};
      setrlimit(RLIMIT_DATA, &limit);
    }
#else
    (void)max_memory_mb;
#endif
    execv(argv[0], argv.data());
    _exit(127);
  }
  close(ends[1]);

  const auto deadline = Clock::now() + std::chrono::duration<double>(timeout_s);
  char buffer[65536];
  while (true) {
    const double left_ms = std::chrono::duration<double, std::milli>(deadline - Clock::now()).count();
    if (left_ms <= 0) {
      result.timed_out = true;
      kill(child, SIGKILL);
      break;
    }
    double wait_ms = std::min(left_ms + 1, 1e9);
#ifdef __APPLE__
    // macOS ignores RLIMIT_DATA, so look at the memory that the child really uses, 100 times per second.
    rusage_info_v2 usage{};
    if (max_memory_mb > 0 && proc_pid_rusage(child, RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&usage)) == 0 &&
        usage.ri_phys_footprint > static_cast<std::uint64_t>(max_memory_mb) << 20) {
      result.hit_memory_limit = true;
      kill(child, SIGKILL);
      break;
    }
    wait_ms = std::min(wait_ms, 10.0);
#endif
    pollfd watch{ends[0], POLLIN, 0};
    const int ready = poll(&watch, 1, static_cast<int>(wait_ms));
    if (ready < 0 && errno != EINTR) break;
    if (ready <= 0) continue;
    const ssize_t got = read(ends[0], buffer, sizeof buffer);
    if (got > 0)
      result.output.append(buffer, static_cast<std::size_t>(got));
    else if (got == 0 || errno != EINTR)
      break;
  }
  close(ends[0]);

  int status = 0;
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFSIGNALED(status))
    result.crash = std::format("signal {} ({})", WTERMSIG(status), strsignal(WTERMSIG(status)));
  else
    result.exit_code = WEXITSTATUS(status);
  return result;
}

std::string own_path() {
  std::string path(4096, '\0');
#ifdef __APPLE__
  auto size = static_cast<std::uint32_t>(path.size());
  _NSGetExecutablePath(path.data(), &size);
  path.resize(std::strlen(path.c_str()));
#else
  const ssize_t length = readlink("/proc/self/exe", path.data(), path.size());
  path.resize(length > 0 ? static_cast<std::size_t>(length) : 0);
#endif
  return path;
}

int process_id() { return getpid(); }

void prepare_process() {}

#endif

}  // namespace simrun
