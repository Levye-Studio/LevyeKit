#include "SemanticRecoveryClassifier.hpp"
#include "ConversionBackup.hpp"
#include "SemanticRecoveryMetadata.hpp"
#include "SHA256.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>

namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
struct Record {
  fs::path path;
  bool existed;
  std::string before, after;
};

bool ReadRegular(const fs::path& path, std::string& bytes) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream in(path, std::ios::binary);
  bytes.assign(std::istreambuf_iterator<char>(in), {});
  return in.good() || in.eof();
}
bool Digest(const std::string& value) {
  return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}
bool SafeRelative(const fs::path& path) {
  if (path.empty() || path.is_absolute() || path.has_root_name())
    return false;
  for (const auto& part : path)
    if (part.empty() || part == "." || part == "..")
      return false;
  const auto text = path.generic_string();
  return text.find('\\') == std::string::npos && text.find(':') == std::string::npos;
}
bool EvidencePresent(const fs::path& path, bool& present) {
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  if (ec == std::errc::no_such_file_or_directory) {
    present = false;
    return true;
  }
  if (ec || !fs::is_regular_file(status))
    return false;
  present = true;
  return true;
}
bool SafeComponents(const fs::path& root, const fs::path& relative) {
  fs::path current = root;
  for (const auto& part : relative) {
    current /= part;
    std::error_code ec;
    const auto status = fs::symlink_status(current, ec);
    if (ec == std::errc::no_such_file_or_directory)
      continue;
    if (ec || fs::is_symlink(status))
      return false;
    if (current != root / relative && !fs::is_directory(status))
      return false;
  }
  return true;
}
bool ParseRecords(const std::string& manifest, std::vector<Record>& records) {
  constexpr std::string_view header = "levye-convert-backup-v2\n";
  if (!manifest.starts_with(header))
    return false;
  std::istringstream rows(manifest.substr(header.size()));
  std::set<std::string> names, folded;
  for (std::string row; std::getline(rows, row);) {
    std::istringstream fields(row);
    std::string path, before, after, extra;
    int existed = -1;
    if (!(fields >> std::quoted(path) >> existed >> before >> after) || (fields >> extra) ||
        (existed != 0 && existed != 1) || !Digest(after) ||
        (existed ? !Digest(before) : before != "-") || !SafeRelative(path) ||
        path.find("//") != std::string::npos ||
        path != fs::path(path).lexically_normal().generic_string() || !names.insert(path).second)
      return false;
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!folded.insert(lower).second)
      return false;
    for (const auto& other : folded)
      if (other != lower && (other.starts_with(lower + "/") || lower.starts_with(other + "/")))
        return false;
    for (const auto& other : names)
      if (other != path && (other.starts_with(path + "/") || path.starts_with(other + "/")))
        return false;
    records.push_back({path, existed == 1, before, after});
  }
  return !records.empty();
}
bool RollbackMarker(const fs::path& path, bool& present) {
  if (!EvidencePresent(path, present))
    return false;
  if (!present)
    return true;
  std::string bytes;
  return ReadRegular(path, bytes) && bytes == "levye-convert-rollback-v1\n";
}
SemanticRecoveryClassification Refuse(std::string reason) {
  return {SemanticRecoveryState::Invalid, {}, std::move(reason)};
}
}  // namespace

SemanticRecoveryClassification ClassifySemanticRecovery(const fs::path& trustedRoot,
                                                        const fs::path& backup) {
  std::error_code ec;
  if (trustedRoot.empty() || !fs::is_directory(fs::symlink_status(trustedRoot, ec)) || ec ||
      fs::canonical(trustedRoot, ec) != trustedRoot || ec)
    return Refuse("project root is not an established canonical directory");
  const auto ownership = Levye::ClassifyBackupOwnership(trustedRoot, backup);
  if (ownership.state == Levye::BackupOwnershipState::LegacyUnmarked)
    return {SemanticRecoveryState::MissingSemanticIdentity,
            {},
            "unmarked v2 backup has no semantic owner"};
  if (ownership.reason == "Semantic marker has no metadata")
    return {SemanticRecoveryState::MissingSemanticIdentity,
            {},
            "semantic owner has no semantic metadata"};
  if (ownership.reason == "Aliased v2 record paths" ||
      ownership.reason == "Conflicting v2 record paths" ||
      ownership.reason == "Unsafe v2 record path")
    return Refuse("v2 record inventory is unsafe");
  const bool rollbackConflict =
      ownership.state == Levye::BackupOwnershipState::Ambiguous &&
      ownership.reason == "Semantic owner conflicts with strict rollback evidence";
  if (ownership.state != Levye::BackupOwnershipState::SemanticOwned && !rollbackConflict)
    return Refuse("semantic backup ownership is invalid: " + ownership.reason);
  SemanticRecoveryIdentity identity;
  std::string error;
  if (!ReadSemanticRecoveryMetadata(backup, trustedRoot, identity, error)) {
    bool present = false;
    std::string manifest, sidecar;
    std::vector<Record> records;
    if (error != "Unsafe root or backup" && EvidencePresent(backup / "semantic.meta", present) &&
        !present && ReadRegular(backup / "manifest.txt", manifest) &&
        ReadRegular(backup / "manifest.sha256", sidecar) &&
        sidecar == Levye::SHA256(manifest) + "\n" && ParseRecords(manifest, records))
      return {SemanticRecoveryState::MissingSemanticIdentity, {}, "semantic identity is absent"};
    return Refuse("invalid semantic metadata: " + error);
  }
  if (identity.transaction != ownership.transaction ||
      identity.manifestSha256 != ownership.manifestSha256)
    return Refuse("semantic owner and metadata identity disagree");
  std::string manifest, sidecar;
  if (!ReadRegular(backup / "manifest.txt", manifest) ||
      !ReadRegular(backup / "manifest.sha256", sidecar) ||
      sidecar != Levye::SHA256(manifest) + "\n" ||
      identity.manifestSha256 != Levye::SHA256(manifest))
    return Refuse("v2 manifest integrity failed");
  std::vector<Record> records;
  if (!ParseRecords(manifest, records))
    return Refuse("v2 record inventory is unsafe");
  bool started = false, completed = false;
  if (!ReadSemanticPublicationMarkers(backup, identity, started, completed, error))
    return Refuse("publication marker evidence is invalid: " + error);
  bool rollbackStarted = false, rollbackComplete = false;
  if (!RollbackMarker(backup / "rollback.started", rollbackStarted) ||
      !RollbackMarker(backup / "rollback.complete", rollbackComplete) ||
      (rollbackComplete && !rollbackStarted))
    return Refuse("rollback evidence is invalid");
  bool recoveryStarted = false, recoveryCompleted = false;
  bool recoveryStartPresent = false, recoveryCompletePresent = false;
  if (!EvidencePresent(backup / "recovery.started", recoveryStartPresent) ||
      !EvidencePresent(backup / "recovery.complete", recoveryCompletePresent))
    return Refuse("unsafe recovery marker evidence");
  if (recoveryStartPresent || recoveryCompletePresent)
    if (!ReadSemanticRecoveryMarkers(backup, identity, recoveryStarted, recoveryCompleted, error))
      return Refuse("invalid recovery marker evidence: " + error);
  bool semanticRollbackStarted = false, semanticRollbackCompleted = false;
  bool rollbackStartPresent = false, rollbackCompletePresent = false;
  if (!EvidencePresent(backup / "semantic-rollback.started", rollbackStartPresent) ||
      !EvidencePresent(backup / "semantic-rollback.complete", rollbackCompletePresent))
    return Refuse("unsafe semantic rollback marker evidence");
  if (rollbackStartPresent || rollbackCompletePresent)
    if (!ReadSemanticRollbackMarkers(backup, identity, semanticRollbackStarted,
                                     semanticRollbackCompleted, error))
      return Refuse("invalid semantic rollback marker evidence: " + error);
  SemanticRecoveryClassification result;
  bool allOriginal = true, allGenerated = true, unexpected = false, missingReplacement = false;
  for (const auto& record : records) {
    if (!SafeComponents(trustedRoot, record.path))
      return Refuse("unsafe destination component");
    if (record.existed) {
      if (!fs::is_directory(fs::symlink_status(backup / "original", ec)) || ec)
        return Refuse("unsafe original backup directory");
      const auto original = backup / "original" / record.path;
      if (!SafeComponents(backup / "original", record.path))
        return Refuse("unsafe original backup component");
      std::string bytes;
      if (!ReadRegular(original, bytes) || Levye::SHA256(bytes) != record.before)
        return Refuse("original backup bytes are missing or corrupt");
    }
    const auto destination = trustedRoot / record.path;
    bool present = false;
    if (!EvidencePresent(destination, present))
      return Refuse("unsafe or unreadable destination");
    SemanticFileState state = SemanticFileState::Missing;
    if (present) {
      std::string bytes;
      if (!ReadRegular(destination, bytes))
        return Refuse("destination is unreadable");
      const auto hash = Levye::SHA256(bytes);
      const bool before = record.existed && hash == record.before;
      const bool after = hash == record.after;
      state = before && after ? SemanticFileState::Both
              : before        ? SemanticFileState::Original
              : after         ? SemanticFileState::Generated
                              : SemanticFileState::Unexpected;
    }
    result.files.push_back(
        {record.path, record.existed, state, record.existed ? record.before : "", record.after});
    const bool original = state == SemanticFileState::Original ||
                          state == SemanticFileState::Both ||
                          (!record.existed && state == SemanticFileState::Missing);
    const bool generated =
        state == SemanticFileState::Generated || state == SemanticFileState::Both;
    allOriginal &= original;
    allGenerated &= generated;
    unexpected |= state == SemanticFileState::Unexpected;
    missingReplacement |= record.existed && state == SemanticFileState::Missing;
  }
  if (semanticRollbackCompleted) {
    if (!allOriginal)
      return Refuse("semantic rollback completion conflicts with destination contents");
    result.state = SemanticRecoveryState::SemanticRollbackCompleted;
  } else if (semanticRollbackStarted) {
    if (unexpected)
      return Refuse("semantic rollback destination contains unexpected bytes");
    result.state = SemanticRecoveryState::SemanticRollbackStarted;
  } else if (recoveryCompleted) {
    if (!allOriginal)
      return Refuse("recovery completion conflicts with destination contents");
    result.state = SemanticRecoveryState::RecoveryCompleted;
  } else if (recoveryStarted)
    result.state = SemanticRecoveryState::RecoveryStartedIncomplete;
  else if (rollbackStarted)
    result.state = SemanticRecoveryState::RollbackEvidence;
  else if (completed)
    result.state =
        allGenerated ? SemanticRecoveryState::Completed : SemanticRecoveryState::CompletedChanged;
  else if (started)
    result.state = SemanticRecoveryState::StartedIncomplete;
  else if (allOriginal)
    result.state = SemanticRecoveryState::Prepared;
  else
    return Refuse("destination changed before publication start");
  if (unexpected ||
      (missingReplacement && !started && !rollbackStarted && !semanticRollbackStarted))
    return Refuse("destination contents are unsuitable for automatic recovery");
  return result;
}
SemanticRecoveryClassification ClassifyCompletedSemanticRollback(const fs::path& trustedRoot,
                                                                 const fs::path& backup) {
  auto classified = ClassifySemanticRecovery(trustedRoot, backup);
  if (classified.state == SemanticRecoveryState::Completed ||
      classified.state == SemanticRecoveryState::SemanticRollbackStarted ||
      classified.state == SemanticRecoveryState::SemanticRollbackCompleted)
    return classified;
  return Refuse(classified.reason.empty() ? "completed semantic rollback is ineligible"
                                          : classified.reason);
}
}  // namespace LevyeCLI
