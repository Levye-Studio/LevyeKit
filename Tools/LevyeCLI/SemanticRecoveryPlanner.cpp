#include "SemanticRecoveryPlanner.hpp"
#include "SemanticRecoveryMetadata.hpp"

namespace LevyeCLI {
SemanticRecoveryPlan PlanSemanticRecovery(const std::filesystem::path& trustedRoot,
                                          const std::filesystem::path& backup,
                                          bool allowRecoveryStarted) {
  SemanticRecoveryPlan plan;
  const auto classified = ClassifySemanticRecovery(trustedRoot, backup);
  if (classified.state != SemanticRecoveryState::StartedIncomplete &&
      !(allowRecoveryStarted &&
        classified.state == SemanticRecoveryState::RecoveryStartedIncomplete)) {
    plan.reason = classified.reason.empty() ? "Transaction is not an interrupted publication"
                                            : classified.reason;
    return plan;
  }
  SemanticRecoveryIdentity identity;
  if (!ReadSemanticRecoveryMetadata(backup, trustedRoot, identity, plan.reason))
    return plan;
  std::vector<SemanticRecoveryAction> actions;
  actions.reserve(classified.files.size());
  for (const auto& file : classified.files) {
    SemanticRecoveryAction action;
    action.relativePath = file.relativePath;
    action.originalBackupPath =
        file.replaced ? backup / "original" / file.relativePath : std::filesystem::path{};
    action.expectedState = file.state;
    action.originalSha256 = file.originalSha256;
    action.generatedSha256 = file.generatedSha256;
    if (file.replaced) {
      switch (file.state) {
        case SemanticFileState::Original:
        case SemanticFileState::Both:
          action.kind = SemanticRecoveryActionKind::Keep;
          break;
        case SemanticFileState::Generated:
        case SemanticFileState::Missing:
          action.kind = SemanticRecoveryActionKind::RestoreOriginal;
          break;
        default:
          plan.reason = "Unsupported replaced-file state";
          return plan;
      }
    } else {
      switch (file.state) {
        case SemanticFileState::Missing:
          action.kind = SemanticRecoveryActionKind::KeepAbsent;
          break;
        case SemanticFileState::Generated:
          action.kind = SemanticRecoveryActionKind::RemoveGenerated;
          break;
        default:
          plan.reason = "Unsupported created-file state";
          return plan;
      }
    }
    actions.push_back(std::move(action));
  }
  plan.trustedRoot = identity.root;
  plan.backup = backup;
  plan.transaction = identity.transaction;
  plan.manifestSha256 = identity.manifestSha256;
  plan.metadataSha256 = identity.metadataSha256;
  plan.inventorySha256 = identity.inventorySha256;
  plan.lifecycleState = classified.state;
  plan.actions = std::move(actions);
  plan.eligible = true;
  return plan;
}
SemanticRollbackPlan PlanCompletedSemanticRollback(const std::filesystem::path& trustedRoot,
                                                   const std::filesystem::path& backup) {
  SemanticRollbackPlan plan;
  const auto classified = ClassifyCompletedSemanticRollback(trustedRoot, backup);
  if (classified.state != SemanticRecoveryState::Completed &&
      classified.state != SemanticRecoveryState::SemanticRollbackStarted &&
      classified.state != SemanticRecoveryState::SemanticRollbackCompleted) {
    plan.reason =
        classified.reason.empty() ? "Completed semantic rollback is ineligible" : classified.reason;
    return plan;
  }
  SemanticRecoveryIdentity identity;
  if (!ReadSemanticRecoveryMetadata(backup, trustedRoot, identity, plan.reason))
    return plan;
  std::vector<SemanticRecoveryAction> actions;
  if (classified.state != SemanticRecoveryState::SemanticRollbackCompleted) {
    actions.reserve(classified.files.size());
    for (const auto& file : classified.files) {
      SemanticRecoveryAction action;
      action.relativePath = file.relativePath;
      action.originalBackupPath =
          file.replaced ? backup / "original" / file.relativePath : std::filesystem::path{};
      action.expectedState = file.state;
      action.originalSha256 = file.originalSha256;
      action.generatedSha256 = file.generatedSha256;
      if (file.replaced) {
        if (file.state == SemanticFileState::Both ||
            (classified.state == SemanticRecoveryState::SemanticRollbackStarted &&
             file.state == SemanticFileState::Original))
          action.kind = SemanticRecoveryActionKind::Keep;
        else if (file.state == SemanticFileState::Generated ||
                 (classified.state == SemanticRecoveryState::SemanticRollbackStarted &&
                  file.state == SemanticFileState::Missing))
          action.kind = SemanticRecoveryActionKind::RestoreOriginal;
        else {
          plan.reason = "Unsupported replaced destination in completed rollback";
          return plan;
        }
      } else if (file.state == SemanticFileState::Generated)
        action.kind = SemanticRecoveryActionKind::RemoveGenerated;
      else if (classified.state == SemanticRecoveryState::SemanticRollbackStarted &&
               file.state == SemanticFileState::Missing)
        action.kind = SemanticRecoveryActionKind::KeepAbsent;
      else {
        plan.reason = "Unsupported created destination in completed rollback";
        return plan;
      }
      actions.push_back(std::move(action));
    }
  }
  plan.trustedRoot = identity.root;
  plan.backup = backup;
  plan.transaction = identity.transaction;
  plan.manifestSha256 = identity.manifestSha256;
  plan.metadataSha256 = identity.metadataSha256;
  plan.inventorySha256 = identity.inventorySha256;
  plan.lifecycleState = classified.state;
  plan.alreadyCompleted = classified.state == SemanticRecoveryState::SemanticRollbackCompleted;
  plan.actions = std::move(actions);
  plan.eligible = true;
  return plan;
}
}  // namespace LevyeCLI
