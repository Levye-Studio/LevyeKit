#pragma once

#include "SemanticRecoveryClassifier.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {
/** @brief Read-only proposal for one verified destination. */
enum class SemanticRecoveryActionKind { Keep, RestoreOriginal, RemoveGenerated, KeepAbsent };

/** @brief Expected evidence and proposed action for one v2 record. */
struct SemanticRecoveryAction {
  std::filesystem::path relativePath;
  std::filesystem::path originalBackupPath;
  SemanticFileState expectedState = SemanticFileState::Unsafe;
  SemanticRecoveryActionKind kind = SemanticRecoveryActionKind::Keep;
  std::string originalSha256;
  std::string generatedSha256;
};

/** @brief Unpersisted plan; a future executor must revalidate all evidence. */
struct SemanticRecoveryPlan {
  bool eligible = false;
  std::filesystem::path trustedRoot;
  std::filesystem::path backup;
  std::string transaction;
  std::string manifestSha256;
  std::string metadataSha256;
  std::string inventorySha256;
  SemanticRecoveryState lifecycleState = SemanticRecoveryState::Invalid;
  std::vector<SemanticRecoveryAction> actions;
  std::string reason;
};
/** @brief Read-only completed-publication rollback proposal; not an executor input. */
struct SemanticRollbackPlan {
  bool eligible = false;
  bool alreadyCompleted = false;
  std::filesystem::path trustedRoot;
  std::filesystem::path backup;
  std::string transaction;
  std::string manifestSha256;
  std::string metadataSha256;
  std::string inventorySha256;
  SemanticRecoveryState lifecycleState = SemanticRecoveryState::Invalid;
  std::vector<SemanticRecoveryAction> actions;
  std::string reason;
};

/** @brief Classifies fresh evidence and proposes safe actions without filesystem mutation.
 * @param trustedRoot Explicit canonical project root.
 * @param backup Explicitly selected semantic v2 backup directory.
 * @param allowRecoveryStarted Enables read-only resumption planning; the existing
 * executor uses the default initial-publication scope.
 * @return A complete eligible plan or a refusal with no actions.
 */
[[nodiscard]] SemanticRecoveryPlan PlanSemanticRecovery(const std::filesystem::path& trustedRoot,
                                                        const std::filesystem::path& backup,
                                                        bool allowRecoveryStarted = false);
/** @brief Freshly classifies an explicit completed semantic backup without writing files. */
[[nodiscard]] SemanticRollbackPlan PlanCompletedSemanticRollback(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup);
}  // namespace LevyeCLI
