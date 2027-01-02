#pragma once

#include "SemanticRecoveryExecutor.hpp"
#include <filesystem>
#include <string>

namespace LevyeCLI {
/** @brief Internal outcome of one explicit semantic recovery lifecycle attempt. */
struct SemanticRecoveryLifecycleResult {
  bool success = false;
  bool alreadyCompleted = false;
  std::vector<SemanticRecoveryAction> completedActions;
  std::string error;
};
/** @brief Disposable-fixture boundaries around final recovery verification. */
enum class SemanticRecoveryLifecycleBoundary {
  AfterExecution,
  BeforeCompletion,
  CompletionCreated
};
using SemanticRecoveryLifecycleProbe =
    std::function<void(SemanticRecoveryLifecycleBoundary, const std::filesystem::path&)>;

/** @brief Starts or resumes recovery using validated markers and the controlled executor.
 * @warning This internal entry point is intended only for disposable fixtures.
 */
[[nodiscard]] SemanticRecoveryLifecycleResult RecoverSemanticPublication(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup,
    const SemanticRecoveryExecutionProbe& executionProbe = {},
    const Levye::TransactionFailureInjection* restoreInjection = nullptr,
    const SemanticRecoveryLifecycleProbe& lifecycleProbe = {});
}  // namespace LevyeCLI
