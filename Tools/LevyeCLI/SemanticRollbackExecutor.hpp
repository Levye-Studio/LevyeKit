#pragma once
#include "SemanticRecoveryPlanner.hpp"
#include <cstddef>
#include <functional>
#include <string>
#include <vector>
namespace Levye {
struct TransactionFailureInjection;
}
namespace LevyeCLI {
enum class SemanticRollbackExecutionBoundary { BeforeRestore, BeforeRemove, AfterRemove };
using SemanticRollbackExecutionProbe =
    std::function<bool(SemanticRollbackExecutionBoundary, std::size_t)>;
struct SemanticRollbackExecutionResult {
  bool success = false;
  std::vector<SemanticRecoveryAction> completed;
  std::string error;
};
[[nodiscard]] SemanticRollbackExecutionResult ExecuteCompletedSemanticRollback(
    const SemanticRollbackPlan& proposed, const SemanticRollbackExecutionProbe& probe = {},
    const Levye::TransactionFailureInjection* restoreInjection = nullptr);
}  // namespace LevyeCLI
