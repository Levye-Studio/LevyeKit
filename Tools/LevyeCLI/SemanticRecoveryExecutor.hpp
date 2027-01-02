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
/** @brief Internal disposable-fixture failure boundaries. */
enum class SemanticRecoveryExecutionBoundary { BeforeRestore, BeforeRemove, AfterRemove };
using SemanticRecoveryExecutionProbe =
    std::function<bool(SemanticRecoveryExecutionBoundary, std::size_t)>;

/** @brief Actual completed recovery actions and any failure; no lifecycle marker is written. */
struct SemanticRecoveryExecutionResult {
  bool success = false;
  std::vector<SemanticRecoveryAction> completed;
  std::string error;
};

/** @brief Revalidates a proposed interrupted-publication plan and applies controlled actions.
 * @warning Only call for disposable projects. Process interruption is not handled here.
 */
[[nodiscard]] SemanticRecoveryExecutionResult ExecuteSemanticRecovery(
    const SemanticRecoveryPlan& proposed, const SemanticRecoveryExecutionProbe& probe = {},
    const Levye::TransactionFailureInjection* restoreInjection = nullptr,
    bool allowRecoveryStarted = false);
}  // namespace LevyeCLI
