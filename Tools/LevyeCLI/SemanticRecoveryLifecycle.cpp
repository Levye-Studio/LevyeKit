#include "SemanticRecoveryLifecycle.hpp"
#include "SemanticRecoveryClassifier.hpp"
#include "SemanticRecoveryMetadata.hpp"
#include "SemanticRecoveryPlanner.hpp"

namespace LevyeCLI {
namespace {
bool SameEvidence(const SemanticRecoveryPlan& before, const SemanticRecoveryPlan& after) {
  if (!before.eligible || !after.eligible || before.trustedRoot != after.trustedRoot ||
      before.backup != after.backup || before.transaction != after.transaction ||
      before.manifestSha256 != after.manifestSha256 ||
      before.metadataSha256 != after.metadataSha256 ||
      before.inventorySha256 != after.inventorySha256 ||
      before.actions.size() != after.actions.size())
    return false;
  for (std::size_t i = 0; i < before.actions.size(); ++i) {
    const auto& a = before.actions[i];
    const auto& b = after.actions[i];
    if (a.relativePath != b.relativePath || a.originalBackupPath != b.originalBackupPath ||
        a.expectedState != b.expectedState || a.originalSha256 != b.originalSha256 ||
        a.generatedSha256 != b.generatedSha256 || a.kind != b.kind)
      return false;
  }
  return true;
}
bool FullyRestored(const SemanticRecoveryClassification& classified) {
  if (classified.state != SemanticRecoveryState::RecoveryStartedIncomplete)
    return false;
  for (const auto& file : classified.files)
    if (file.replaced
            ? file.state != SemanticFileState::Original && file.state != SemanticFileState::Both
            : file.state != SemanticFileState::Missing)
      return false;
  return true;
}
}  // namespace

SemanticRecoveryLifecycleResult RecoverSemanticPublication(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup,
    const SemanticRecoveryExecutionProbe& executionProbe,
    const Levye::TransactionFailureInjection* restoreInjection,
    const SemanticRecoveryLifecycleProbe& lifecycleProbe) {
  SemanticRecoveryLifecycleResult result;
  const auto initial = ClassifySemanticRecovery(trustedRoot, backup);
  if (initial.state == SemanticRecoveryState::RecoveryCompleted) {
    result.alreadyCompleted = true;
    result.error = "Semantic recovery already completed";
    return result;
  }
  if (initial.state != SemanticRecoveryState::StartedIncomplete &&
      initial.state != SemanticRecoveryState::RecoveryStartedIncomplete) {
    result.error = initial.reason.empty() ? "Semantic recovery is ineligible" : initial.reason;
    return result;
  }
  const auto before = PlanSemanticRecovery(trustedRoot, backup, true);
  if (!before.eligible || before.lifecycleState != initial.state) {
    result.error = "Fresh recovery plan does not match classification";
    return result;
  }
  SemanticRecoveryIdentity identity;
  if (!ReadSemanticRecoveryMetadata(backup, trustedRoot, identity, result.error) ||
      before.transaction != identity.transaction ||
      before.manifestSha256 != identity.manifestSha256 ||
      before.metadataSha256 != identity.metadataSha256 ||
      before.inventorySha256 != identity.inventorySha256) {
    if (result.error.empty())
      result.error = "Recovery transaction identity changed";
    return result;
  }
  if (initial.state == SemanticRecoveryState::StartedIncomplete &&
      !WriteSemanticRecoveryMarker(backup, identity, false, result.error))
    return result;
  bool started = false, completed = false;
  if (!ReadSemanticRecoveryMarkers(backup, identity, started, completed, result.error) ||
      !started || completed) {
    if (result.error.empty())
      result.error = "Recovery start evidence is invalid";
    return result;
  }
  const auto fresh = PlanSemanticRecovery(trustedRoot, backup, true);
  if (fresh.lifecycleState != SemanticRecoveryState::RecoveryStartedIncomplete ||
      !SameEvidence(before, fresh)) {
    result.error = "Recovery plan changed after start evidence";
    return result;
  }
  const auto execution = ExecuteSemanticRecovery(fresh, executionProbe, restoreInjection, true);
  result.completedActions = execution.completed;
  if (!execution.success) {
    result.error = execution.error;
    return result;
  }
  if (lifecycleProbe)
    lifecycleProbe(SemanticRecoveryLifecycleBoundary::AfterExecution, backup);
  if (!FullyRestored(ClassifySemanticRecovery(trustedRoot, backup))) {
    result.error = "Recovered destinations failed independent verification";
    return result;
  }
  if (lifecycleProbe)
    lifecycleProbe(SemanticRecoveryLifecycleBoundary::BeforeCompletion, backup);
  if (!WriteSemanticRecoveryMarker(backup, identity, true, result.error, [&] {
        if (lifecycleProbe)
          lifecycleProbe(SemanticRecoveryLifecycleBoundary::CompletionCreated, backup);
      }))
    return result;
  if (!ReadSemanticRecoveryMarkers(backup, identity, started, completed, result.error) ||
      !started || !completed ||
      ClassifySemanticRecovery(trustedRoot, backup).state !=
          SemanticRecoveryState::RecoveryCompleted) {
    if (result.error.empty())
      result.error = "Recovery completion evidence is inconsistent";
    return result;
  }
  result.success = true;
  return result;
}
}  // namespace LevyeCLI
