#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief How a bounded native child process finished. */
enum class ProcessOutcome { Exited, LaunchFailed, TimedOut, OutputLimit, Abnormal };

/** @brief Explicit, shell-free process invocation. Strings are UTF-8 on Windows.
 * @note The environment replaces the inherited environment; provide every variable needed.
 */
struct ProcessRequest {
  std::filesystem::path executable;
  std::vector<std::string> arguments;
  std::filesystem::path workingDirectory;
  std::map<std::string, std::string> environment;
  std::chrono::milliseconds timeout{10000};
  std::size_t stdoutLimit = 1024 * 1024;
  std::size_t stderrLimit = 1024 * 1024;
};

/** @brief Captured output and termination details for one process.
 * @note exitCode is meaningful for ProcessOutcome::Exited. terminationSignal is
 * populated for a signaled child on POSIX; error describes launch or management
 * failures without treating captured stderr as a process-management error.
 */
struct ProcessResult {
  ProcessOutcome outcome = ProcessOutcome::LaunchFailed;
  int exitCode = -1;
  int terminationSignal = 0;
  std::string standardOutput;
  std::string standardError;
  std::string error;
};

/** @brief Runs an explicit executable without a shell or PATH lookup.
 * @param request Validated executable, arguments, directory, environment and limits.
 * @return Bounded output and a distinct completion or failure outcome.
 */
[[nodiscard]] ProcessResult RunNativeProcess(const ProcessRequest& request);

}  // namespace LevyeCLI
