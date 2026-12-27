#include "NativeProcess.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <limits>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <thread>
#include "ProcessArguments.hpp"
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace LevyeCLI {
namespace {

/** @brief Rejects malformed arguments before any child is launched. */
bool Valid(const ProcessRequest& request, std::string& error) {
  if (!request.executable.is_absolute() || request.workingDirectory.empty() ||
      !request.workingDirectory.is_absolute() || request.timeout.count() <= 0 ||
      request.stdoutLimit == 0 || request.stderrLimit == 0) {
    error = "Expected absolute executable/directory and positive timeout/output limits";
    return false;
  }
  const auto clean = [](const std::string& value) { return value.find('\0') == std::string::npos; };
  for (const auto& arg : request.arguments)
    if (!clean(arg)) {
      error = "Argument contains NUL";
      return false;
    }
  for (const auto& [key, value] : request.environment)
    if (key.empty() || key.find('=') != std::string::npos || !clean(key) || !clean(value)) {
      error = "Invalid environment entry";
      return false;
    }
  return true;
}

#ifdef _WIN32
/** @brief RAII wrapper for a Windows kernel handle. */
struct Handle {
  HANDLE value = nullptr;
  ~Handle() {
    if (value && value != INVALID_HANDLE_VALUE)
      CloseHandle(value);
  }
  Handle() = default;
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
};

/** @brief Encodes one argv item using Windows CRT backslash/quote rules. */
std::wstring Quote(std::wstring_view value) {
  std::wstring result = L"\"";
  std::size_t slash = 0;
  for (wchar_t ch : value) {
    if (ch == L'\\') {
      ++slash;
      continue;
    }
    if (ch == L'"') {
      result.append(slash * 2 + 1, L'\\');
      result += ch;
      slash = 0;
      continue;
    }
    result.append(slash, L'\\');
    slash = 0;
    result += ch;
  }
  result.append(slash * 2, L'\\');
  return result + L'"';
}

void Drain(HANDLE pipe, std::string& output, std::size_t limit, std::atomic<bool>& exceeded) {
  char buffer[4096];
  DWORD count = 0;
  while (ReadFile(pipe, buffer, sizeof(buffer), &count, nullptr) && count) {
    const auto available = output.size() < limit ? limit - output.size() : 0;
    output.append(buffer, std::min<std::size_t>(available, count));
    if (count > available)
      exceeded.store(true);
  }
}

ProcessResult Execute(const ProcessRequest& request) {
  ProcessResult result;
  Handle outRead, outWrite, errRead, errWrite, job, process, thread;
  SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  if (!CreatePipe(&outRead.value, &outWrite.value, &security, 0) ||
      !CreatePipe(&errRead.value, &errWrite.value, &security, 0)) {
    result.error = "CreatePipe failed: " + std::to_string(GetLastError());
    return result;
  }
  SetHandleInformation(outRead.value, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(errRead.value, HANDLE_FLAG_INHERIT, 0);
  job.value = CreateJobObjectW(nullptr, nullptr);
  if (!job.value) {
    result.error = "CreateJobObject failed";
    return result;
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits,
                               sizeof(limits))) {
    result.error = "SetInformationJobObject failed";
    return result;
  }
  try {
    const std::wstring executable = request.executable.wstring();
    std::wstring command = Quote(executable);
    for (const auto& arg : request.arguments)
      command += L" " + Quote(NativeWide(arg));
    if (command.size() >= 32767) {
      result.error = "Windows command line exceeds 32767 characters";
      return result;
    }
    std::vector<wchar_t> environment;
    for (const auto& [key, value] : request.environment) {
      const std::wstring entry = NativeWide(key) + L"=" + NativeWide(value);
      environment.insert(environment.end(), entry.begin(), entry.end());
      environment.push_back(L'\0');
    }
    environment.push_back(L'\0');
    if (request.environment.empty())
      environment.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = outWrite.value;
    startup.hStdError = errWrite.value;
    PROCESS_INFORMATION info{};
    auto directory = request.workingDirectory.wstring();
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
                        environment.data(), directory.c_str(), &startup, &info)) {
      result.error = "CreateProcessW failed: " + std::to_string(GetLastError());
      return result;
    }
    process.value = info.hProcess;
    thread.value = info.hThread;
    if (!AssignProcessToJobObject(job.value, process.value)) {
      TerminateProcess(process.value, 1);
      result.error = "AssignProcessToJobObject failed: " + std::to_string(GetLastError());
      return result;
    }
    ResumeThread(thread.value);
    CloseHandle(outWrite.value);
    outWrite.value = nullptr;
    CloseHandle(errWrite.value);
    errWrite.value = nullptr;
    std::atomic<bool> exceeded{false};
    std::thread stdoutThread(Drain, outRead.value, std::ref(result.standardOutput),
                             request.stdoutLimit, std::ref(exceeded));
    std::thread stderrThread(Drain, errRead.value, std::ref(result.standardError),
                             request.stderrLimit, std::ref(exceeded));
    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    while (true) {
      const DWORD wait = WaitForSingleObject(process.value, 10);
      if (exceeded.load()) {
        result.outcome = ProcessOutcome::OutputLimit;
        TerminateJobObject(job.value, 1);
        break;
      }
      if (wait == WAIT_OBJECT_0) {
        result.outcome = ProcessOutcome::Exited;
        break;
      }
      if (wait == WAIT_FAILED) {
        result.outcome = ProcessOutcome::Abnormal;
        result.error = "WaitForSingleObject failed";
        TerminateJobObject(job.value, 1);
        break;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        result.outcome = ProcessOutcome::TimedOut;
        TerminateJobObject(job.value, 1);
        break;
      }
    }
    WaitForSingleObject(process.value, INFINITE);
    stdoutThread.join();
    stderrThread.join();
    DWORD exitCode = 0;
    if (result.outcome == ProcessOutcome::Exited && GetExitCodeProcess(process.value, &exitCode)) {
      result.exitCode = static_cast<int>(exitCode);
      if ((exitCode & 0xF0000000u) == 0xC0000000u)
        result.outcome = ProcessOutcome::Abnormal;  // Windows exception NTSTATUS.
    }
    if (exceeded.load())
      result.outcome = ProcessOutcome::OutputLimit;
  } catch (const std::exception& error) {
    result.error = error.what();
  }
  return result;
}
#else
/** @brief Closes a POSIX descriptor on every return path. */
struct Fd {
  int value = -1;
  ~Fd() {
    if (value >= 0)
      close(value);
  }
  Fd() = default;
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
};

bool Pipe(Fd& readEnd, Fd& writeEnd) {
  int pair[2];
  if (pipe(pair) != 0)
    return false;
  readEnd.value = pair[0];
  writeEnd.value = pair[1];
  return true;
}

void NonBlocking(int descriptor) {
  const int flags = fcntl(descriptor, F_GETFL, 0);
  if (flags >= 0)
    fcntl(descriptor, F_SETFL, flags | O_NONBLOCK);
}

void Consume(Fd& stream, std::string& output, std::size_t limit, bool& exceeded) {
  char buffer[4096];
  while (stream.value >= 0) {
    const ssize_t count = read(stream.value, buffer, sizeof(buffer));
    if (count > 0) {
      const auto available = output.size() < limit ? limit - output.size() : 0;
      output.append(buffer, std::min<std::size_t>(available, count));
      if (static_cast<std::size_t>(count) > available) {
        exceeded = true;
        break;
      }
    } else if (count == 0) {
      close(stream.value);
      stream.value = -1;
    } else if (errno == EINTR)
      continue;
    else if (errno == EAGAIN || errno == EWOULDBLOCK)
      break;
    else {
      close(stream.value);
      stream.value = -1;
    }
  }
}

ProcessResult Execute(const ProcessRequest& request) {
  ProcessResult result;
  // Prepare all allocations before fork; the child uses only async-signal-safe calls.
  const std::string executable = request.executable.string();
  const std::string directory = request.workingDirectory.string();
  std::vector<std::string> argvStore{executable};
  argvStore.insert(argvStore.end(), request.arguments.begin(), request.arguments.end());
  std::vector<char*> argv;
  for (auto& item : argvStore)
    argv.push_back(item.data());
  argv.push_back(nullptr);
  std::vector<std::string> envStore;
  for (const auto& [key, value] : request.environment)
    envStore.push_back(key + "=" + value);
  std::vector<char*> env;
  for (auto& item : envStore)
    env.push_back(item.data());
  env.push_back(nullptr);
  Fd outRead, outWrite, errRead, errWrite, launchRead, launchWrite;
  if (!Pipe(outRead, outWrite) || !Pipe(errRead, errWrite) || !Pipe(launchRead, launchWrite)) {
    result.error = std::strerror(errno);
    return result;
  }
  fcntl(launchWrite.value, F_SETFD, FD_CLOEXEC);
  const pid_t pid = fork();
  if (pid < 0) {
    result.error = std::strerror(errno);
    return result;
  }
  if (pid == 0) {
    close(outRead.value);
    close(errRead.value);
    close(launchRead.value);
    setpgid(0, 0);
    if (dup2(outWrite.value, STDOUT_FILENO) < 0 || dup2(errWrite.value, STDERR_FILENO) < 0 ||
        chdir(directory.c_str()) != 0) {
      const int code = errno;
      write(launchWrite.value, &code, sizeof(code));
      _exit(127);
    }
    close(outWrite.value);
    close(errWrite.value);
    execve(executable.c_str(), argv.data(), env.data());
    const int code = errno;
    write(launchWrite.value, &code, sizeof(code));
    _exit(127);
  }
  // Close the fork/setpgid race before a timeout can target the process group.
  if (setpgid(pid, pid) != 0 && errno != EACCES && errno != ESRCH) {
    const int groupError = errno;
    // The child may have established its own group before the parent's call.
    if (getpgid(pid) != pid) {
      result.error = std::string("Parent setpgid failed: ") + std::strerror(groupError);
      kill(pid, SIGKILL);
    }
  }
  close(outWrite.value);
  outWrite.value = -1;
  close(errWrite.value);
  errWrite.value = -1;
  close(launchWrite.value);
  launchWrite.value = -1;
  NonBlocking(outRead.value);
  NonBlocking(errRead.value);
  NonBlocking(launchRead.value);
  const auto deadline = std::chrono::steady_clock::now() + request.timeout;
  bool exceeded = false, childDone = false, forced = false;
  int status = 0, launchError = 0;
  while (!childDone || outRead.value >= 0 || errRead.value >= 0 || launchRead.value >= 0) {
    if (!forced && exceeded) {
      result.outcome = ProcessOutcome::OutputLimit;
      kill(-pid, SIGKILL);
      kill(pid, SIGKILL);
      forced = true;
    }
    if (!forced && std::chrono::steady_clock::now() >= deadline) {
      result.outcome = ProcessOutcome::TimedOut;
      kill(-pid, SIGKILL);
      kill(pid, SIGKILL);
      forced = true;
    }
    pollfd fds[3]{};
    nfds_t size = 0;
    for (int descriptor : {outRead.value, errRead.value, launchRead.value})
      if (descriptor >= 0)
        fds[size++] = {descriptor, POLLIN | POLLHUP, 0};
    if (size)
      poll(fds, size, 10);
    else if (!childDone)
      poll(nullptr, 0, 10);
    Consume(outRead, result.standardOutput, request.stdoutLimit, exceeded);
    Consume(errRead, result.standardError, request.stderrLimit, exceeded);
    if (launchRead.value >= 0) {
      const ssize_t count = read(launchRead.value, &launchError, sizeof(launchError));
      if (count > 0 || count == 0) {
        close(launchRead.value);
        launchRead.value = -1;
      }
    }
    if (!childDone) {
      const pid_t waited = waitpid(pid, &status, WNOHANG);
      if (waited == pid || (waited < 0 && errno == ECHILD))
        childDone = true;
    }
  }
  if (!childDone)
    waitpid(pid, &status, 0);
  if (launchError) {
    result.outcome = ProcessOutcome::LaunchFailed;
    result.error = std::strerror(launchError);
  } else if (exceeded)
    result.outcome = ProcessOutcome::OutputLimit;
  else if (!forced) {
    if (WIFEXITED(status)) {
      result.outcome = ProcessOutcome::Exited;
      result.exitCode = WEXITSTATUS(status);
    } else {
      result.outcome = ProcessOutcome::Abnormal;
      if (WIFSIGNALED(status))
        result.terminationSignal = WTERMSIG(status);
    }
  }
  return result;
}
#endif
}  // namespace

ProcessResult RunNativeProcess(const ProcessRequest& request) {
  ProcessResult result;
  if (!Valid(request, result.error))
    return result;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(request.executable, ec) || ec) {
    result.error = "Executable is missing or not a regular file";
    return result;
  }
  if (!std::filesystem::is_directory(request.workingDirectory, ec) || ec) {
    result.error = "Working directory is missing";
    return result;
  }
  return Execute(request);
}

}  // namespace LevyeCLI
