#include "SemanticRollbackLifecycle.hpp"
#include "SemanticRecoveryClassifier.hpp"
#include "SemanticRecoveryMetadata.hpp"
namespace LevyeCLI {
namespace {
bool Same(const SemanticRollbackPlan& a, const SemanticRollbackPlan& b) {
  if (!a.eligible || !b.eligible || a.trustedRoot != b.trustedRoot || a.backup != b.backup ||
      a.transaction != b.transaction || a.manifestSha256 != b.manifestSha256 ||
      a.metadataSha256 != b.metadataSha256 || a.inventorySha256 != b.inventorySha256 ||
      a.lifecycleState != b.lifecycleState || a.actions.size() != b.actions.size())
    return false;
  for (size_t i = 0; i < a.actions.size(); ++i) {
    const auto& x = a.actions[i];
    const auto& y = b.actions[i];
    if (x.relativePath != y.relativePath || x.originalBackupPath != y.originalBackupPath ||
        x.expectedState != y.expectedState || x.kind != y.kind ||
        x.originalSha256 != y.originalSha256 || x.generatedSha256 != y.generatedSha256)
      return false;
  }
  return true;
}
bool FullyRestored(const SemanticRecoveryClassification& classified) {
  if (classified.state != SemanticRecoveryState::SemanticRollbackStarted)
    return false;
  for (const auto& file : classified.files)
    if (file.replaced
            ? file.state != SemanticFileState::Original && file.state != SemanticFileState::Both
            : file.state != SemanticFileState::Missing)
      return false;
  return true;
}
}  // namespace
SemanticRollbackLifecycleResult RollbackCompletedSemanticPublication(
    const SemanticRollbackPlan& proposed, const SemanticRollbackExecutionProbe& executionProbe,
    const Levye::TransactionFailureInjection* restoreInjection,
    const SemanticRollbackLifecycleProbe& lifecycleProbe) {
  SemanticRollbackLifecycleResult result;
  const auto initial = PlanCompletedSemanticRollback(proposed.trustedRoot, proposed.backup);
  if (!Same(proposed, initial)) {
    result.error = "Rollback plan is stale, incomplete or ineligible";
    return result;
  }
  if (initial.alreadyCompleted) {
    result.alreadyCompleted = true;
    result.error = "Semantic rollback already completed";
    return result;
  }
  SemanticRecoveryIdentity identity;
  if (!ReadSemanticRecoveryMetadata(initial.backup, initial.trustedRoot, identity, result.error) ||
      identity.transaction != initial.transaction ||
      identity.manifestSha256 != initial.manifestSha256 ||
      identity.metadataSha256 != initial.metadataSha256 ||
      identity.inventorySha256 != initial.inventorySha256) {
    if (result.error.empty())
      result.error = "Rollback identity changed";
    return result;
  }
  if (initial.lifecycleState == SemanticRecoveryState::Completed && lifecycleProbe)
    lifecycleProbe(SemanticRollbackLifecycleBoundary::BeforeStart, initial.backup);
  if (initial.lifecycleState == SemanticRecoveryState::Completed &&
      !WriteSemanticRollbackMarker(initial.backup, identity, false, result.error, [&] {
        if (lifecycleProbe)
          lifecycleProbe(SemanticRollbackLifecycleBoundary::StartCreated, initial.backup);
      }))
    return result;
  bool started = false, completed = false;
  if (!ReadSemanticRollbackMarkers(initial.backup, identity, started, completed, result.error) ||
      !started || completed) {
    if (result.error.empty())
      result.error = "Rollback start evidence is invalid";
    return result;
  }
  if (lifecycleProbe)
    lifecycleProbe(SemanticRollbackLifecycleBoundary::AfterStart, initial.backup);
  const auto fresh = PlanCompletedSemanticRollback(initial.trustedRoot, initial.backup);
  if (fresh.lifecycleState != SemanticRecoveryState::SemanticRollbackStarted ||
      (initial.lifecycleState == SemanticRecoveryState::Completed &&
       (initial.actions.size() != fresh.actions.size() ||
        initial.transaction != fresh.transaction ||
        initial.manifestSha256 != fresh.manifestSha256 ||
        initial.metadataSha256 != fresh.metadataSha256 ||
        initial.inventorySha256 != fresh.inventorySha256))) {
    result.error = "Rollback plan changed after start evidence";
    return result;
  }
  if (initial.lifecycleState == SemanticRecoveryState::SemanticRollbackStarted &&
      !Same(initial, fresh)) {
    result.error = "Rollback plan changed before execution";
    return result;
  }
  if (initial.lifecycleState == SemanticRecoveryState::Completed) {
    for (size_t i = 0; i < initial.actions.size(); ++i) {
      const auto& a = initial.actions[i];
      const auto& b = fresh.actions[i];
      if (a.relativePath != b.relativePath || a.originalBackupPath != b.originalBackupPath ||
          a.expectedState != b.expectedState || a.kind != b.kind ||
          a.originalSha256 != b.originalSha256 || a.generatedSha256 != b.generatedSha256) {
        result.error = "Rollback destination changed after start evidence";
        return result;
      }
    }
  }
  const auto execution = ExecuteCompletedSemanticRollback(fresh, executionProbe, restoreInjection);
  result.completedActions = execution.completed;
  if (!execution.success) {
    result.error = execution.error;
    return result;
  }
  if (lifecycleProbe)
    lifecycleProbe(SemanticRollbackLifecycleBoundary::AfterExecution, initial.backup);
  if (!FullyRestored(ClassifyCompletedSemanticRollback(initial.trustedRoot, initial.backup))) {
    result.error = "Rollback destinations failed independent verification";
    return result;
  }
  if (lifecycleProbe)
    lifecycleProbe(SemanticRollbackLifecycleBoundary::BeforeCompletion, initial.backup);
  if (!WriteSemanticRollbackMarker(initial.backup, identity, true, result.error, [&] {
        if (lifecycleProbe)
          lifecycleProbe(SemanticRollbackLifecycleBoundary::CompletionCreated, initial.backup);
      }))
    return result;
  if (!ReadSemanticRollbackMarkers(initial.backup, identity, started, completed, result.error) ||
      !started || !completed ||
      ClassifyCompletedSemanticRollback(initial.trustedRoot, initial.backup).state !=
          SemanticRecoveryState::SemanticRollbackCompleted) {
    if (result.error.empty())
      result.error = "Rollback completion evidence is inconsistent";
    return result;
  }
  result.success = true;
  return result;
}
}  // namespace LevyeCLI
