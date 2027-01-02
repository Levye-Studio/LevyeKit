#pragma once
#include "SemanticRollbackExecutor.hpp"
#include <filesystem>
#include <functional>
#include <string>
namespace LevyeCLI {
enum class SemanticRollbackLifecycleBoundary {
  BeforeStart,
  StartCreated,
  AfterStart,
  AfterExecution,
  BeforeCompletion,
  CompletionCreated
};
using SemanticRollbackLifecycleProbe =
    std::function<void(SemanticRollbackLifecycleBoundary, const std::filesystem::path&)>;
struct SemanticRollbackLifecycleResult {
  bool success = false;
  bool alreadyCompleted = false;
  std::vector<SemanticRecoveryAction> completedActions;
  std::string error;
};
[[nodiscard]] SemanticRollbackLifecycleResult RollbackCompletedSemanticPublication(
    const SemanticRollbackPlan& proposed, const SemanticRollbackExecutionProbe& executionProbe = {},
    const Levye::TransactionFailureInjection* restoreInjection = nullptr,
    const SemanticRollbackLifecycleProbe& lifecycleProbe = {});
}  // namespace LevyeCLI
