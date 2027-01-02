#include "SemanticRollbackExecutor.hpp"
#include "FileTransaction.hpp"
#include "SHA256.hpp"
#include <filesystem>
#include <fstream>

namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
bool Same(const SemanticRollbackPlan& a, const SemanticRollbackPlan& b) {
  if (!a.eligible || !b.eligible || a.trustedRoot != b.trustedRoot || a.backup != b.backup ||
      a.transaction != b.transaction || a.manifestSha256 != b.manifestSha256 ||
      a.metadataSha256 != b.metadataSha256 || a.inventorySha256 != b.inventorySha256 ||
      a.lifecycleState != b.lifecycleState || a.actions.size() != b.actions.size())
    return false;
  for (std::size_t i = 0; i < a.actions.size(); ++i) {
    const auto& x = a.actions[i];
    const auto& y = b.actions[i];
    if (x.relativePath != y.relativePath || x.originalBackupPath != y.originalBackupPath ||
        x.expectedState != y.expectedState || x.kind != y.kind ||
        x.originalSha256 != y.originalSha256 || x.generatedSha256 != y.generatedSha256)
      return false;
  }
  return true;
}
bool ReadRegular(const fs::path& path, std::string& bytes) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream in(path, std::ios::binary);
  bytes.assign(std::istreambuf_iterator<char>(in), {});
  return in.good() || in.eof();
}
bool SafeComponents(const fs::path& root, const fs::path& relative) {
  fs::path current = root;
  for (const auto& part : relative) {
    current /= part;
    std::error_code ec;
    const auto status = fs::symlink_status(current, ec);
    if (ec == std::errc::no_such_file_or_directory)
      continue;
    if (ec || fs::is_symlink(status) || (current != root / relative && !fs::is_directory(status)))
      return false;
  }
  return true;
}
bool MatchesExpected(const SemanticRollbackPlan& plan, const SemanticRecoveryAction& action) {
  if (!SafeComponents(plan.trustedRoot, action.relativePath))
    return false;
  const auto path = plan.trustedRoot / action.relativePath;
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  if (ec == std::errc::no_such_file_or_directory)
    return action.expectedState == SemanticFileState::Missing;
  if (ec || !fs::is_regular_file(status))
    return false;
  std::string bytes;
  if (!ReadRegular(path, bytes))
    return false;
  const auto hash = Levye::SHA256(bytes);
  switch (action.expectedState) {
    case SemanticFileState::Original:
      return hash == action.originalSha256;
    case SemanticFileState::Generated:
      return hash == action.generatedSha256;
    case SemanticFileState::Both:
      return hash == action.originalSha256 && hash == action.generatedSha256;
    default:
      return false;
  }
}
}  // namespace

SemanticRollbackExecutionResult ExecuteCompletedSemanticRollback(
    const SemanticRollbackPlan& proposed, const SemanticRollbackExecutionProbe& probe,
    const Levye::TransactionFailureInjection* restoreInjection) {
  SemanticRollbackExecutionResult result;
  const auto fresh = PlanCompletedSemanticRollback(proposed.trustedRoot, proposed.backup);
  if (!Same(proposed, fresh) || fresh.alreadyCompleted ||
      fresh.lifecycleState != SemanticRecoveryState::SemanticRollbackStarted) {
    result.error = "Recovery plan is stale, incomplete or ineligible";
    return result;
  }
  std::vector<Levye::PendingFile> restores;
  std::vector<SemanticRecoveryAction> restoreActions;
  for (const auto& action : fresh.actions) {
    if (!MatchesExpected(fresh, action)) {
      result.error = "Destination changed during recovery preflight";
      return result;
    }
    if (action.kind == SemanticRecoveryActionKind::RestoreOriginal) {
      std::error_code backupError;
      if (!fs::is_directory(fs::symlink_status(fresh.backup / "original", backupError)) ||
          backupError || !SafeComponents(fresh.backup / "original", action.relativePath)) {
        result.error = "Unsafe original backup path";
        return result;
      }
      std::string bytes;
      if (!ReadRegular(action.originalBackupPath, bytes) ||
          Levye::SHA256(bytes) != action.originalSha256) {
        result.error = "Original backup bytes changed";
        return result;
      }
      restores.push_back({fresh.trustedRoot / action.relativePath, std::move(bytes),
                          action.expectedState == SemanticFileState::Generated});
      restoreActions.push_back(action);
    }
  }
  for (std::size_t i = 0; i < restoreActions.size(); ++i)
    if (probe && !probe(SemanticRollbackExecutionBoundary::BeforeRestore, i)) {
      result.error = "Injected restoration failure";
      return result;
    }
  for (const auto& action : fresh.actions)
    if (!MatchesExpected(fresh, action)) {
      result.error = "Destination changed before restoration";
      return result;
    }
  if (!restores.empty() &&
      !Levye::CommitFiles(fresh.trustedRoot, restores, result.error, restoreInjection))
    return result;
  result.completed.insert(result.completed.end(), restoreActions.begin(), restoreActions.end());
  if (!result.error.empty())
    return result;
  std::size_t removalIndex = 0;
  for (const auto& action : fresh.actions) {
    if (action.kind != SemanticRecoveryActionKind::RemoveGenerated)
      continue;
    if ((probe && !probe(SemanticRollbackExecutionBoundary::BeforeRemove, removalIndex++)) ||
        !MatchesExpected(fresh, action)) {
      result.error = "Generated destination changed or removal failed";
      return result;
    }
    std::error_code ec;
    if (!fs::remove(fresh.trustedRoot / action.relativePath, ec) || ec) {
      result.error = "Cannot remove verified generated file";
      return result;
    }
    result.completed.push_back(action);
    if (probe && !probe(SemanticRollbackExecutionBoundary::AfterRemove, removalIndex - 1)) {
      result.error = "Injected post-removal failure";
      return result;
    }
  }
  for (const auto& action : fresh.actions) {
    const auto path = fresh.trustedRoot / action.relativePath;
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (action.originalSha256.empty()) {
      if (ec != std::errc::no_such_file_or_directory) {
        result.error = "Created destination remains after recovery";
        return result;
      }
    } else {
      std::string bytes;
      if (!fs::is_regular_file(status) || ec || !ReadRegular(path, bytes) ||
          Levye::SHA256(bytes) != action.originalSha256) {
        result.error = "Restored destination verification failed";
        return result;
      }
    }
  }
  result.success = true;
  return result;
}
}  // namespace LevyeCLI
