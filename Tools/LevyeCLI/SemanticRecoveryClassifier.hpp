#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {
/** @brief Observed destination state; never an instruction to mutate it. */
enum class SemanticFileState { Original, Generated, Both, Missing, Unexpected, Unsafe };

/** @brief One verified v2 manifest record and its current destination observation. */
struct SemanticFileObservation {
  std::filesystem::path relativePath;
  bool replaced = false;
  SemanticFileState state = SemanticFileState::Unsafe;
  std::string originalSha256;  ///< Empty for a file that did not exist before publication.
  std::string generatedSha256;
};

/** @brief Conservative read-only interpretation of one explicitly selected backup. */
enum class SemanticRecoveryState {
  Prepared,
  StartedIncomplete,
  Completed,
  CompletedChanged,
  RollbackEvidence,
  Invalid,
  MissingSemanticIdentity,
  RecoveryStartedIncomplete,
  RecoveryCompleted,
  SemanticRollbackStarted,
  SemanticRollbackCompleted
};

/** @brief Classification and refusal details; no recovery action is implied. */
struct SemanticRecoveryClassification {
  SemanticRecoveryState state = SemanticRecoveryState::Invalid;
  std::vector<SemanticFileObservation> files;
  std::string reason;
};

/** @brief Classifies an explicit backup under a trusted project root without filesystem writes.
 * @param trustedRoot Canonical root established by the caller, not by persisted metadata.
 * @param backup Explicit backup directory; the latest backup is never selected implicitly.
 */
[[nodiscard]] SemanticRecoveryClassification ClassifySemanticRecovery(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup);
/** @brief Requires a valid completed-publication rollback lifecycle and fresh safe destinations. */
[[nodiscard]] SemanticRecoveryClassification ClassifyCompletedSemanticRollback(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup);
}  // namespace LevyeCLI
