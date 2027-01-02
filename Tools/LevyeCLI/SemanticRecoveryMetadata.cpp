#include "SemanticRecoveryMetadata.hpp"
#include "SHA256.hpp"
#include "ConversionBackup.hpp"
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
/** @brief Validates one direct, numbered v2 backup without traversing project symlinks. */
bool SafeBackup(const fs::path& backup, const fs::path& suppliedRoot, fs::path& canonicalRoot) {
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(suppliedRoot, ec)) || ec ||
      !fs::is_directory(fs::symlink_status(backup, ec)) || ec || backup.filename().empty() ||
      backup.parent_path().empty())
    return false;
  canonicalRoot = fs::canonical(suppliedRoot, ec);
  if (ec || fs::canonical(backup.parent_path(), ec) != canonicalRoot || ec)
    return false;
  // A direct child permits system aliases such as /var -> /private/var, but
  // excludes symlinked components inside the project root.
  const auto parent = backup.parent_path().lexically_normal();
  const auto supplied = suppliedRoot.lexically_normal();
  if (parent != supplied && parent != canonicalRoot &&
      (parent.generic_string().starts_with(supplied.generic_string() + "/") ||
       parent.generic_string().starts_with(canonicalRoot.generic_string() + "/")))
    return false;
  const auto name = backup.filename().string();
  constexpr std::string_view base = ".levye-convert-backup";
  if (name == base)
    return true;
  if (!name.starts_with(std::string(base) + "-"))
    return false;
  const auto suffix = std::string_view(name).substr(base.size() + 1);
  unsigned long long number = 0;
  const auto [end, parseError] =
      std::from_chars(suffix.data(), suffix.data() + suffix.size(), number);
  return parseError == std::errc{} && end == suffix.data() + suffix.size() && number >= 2 &&
         std::to_string(number) == suffix;
}
/** @brief Uses component checks compatible with existing v2 relative paths. */
bool SafeRecordPath(const fs::path& path) {
  if (path.empty() || path.is_absolute() || path.has_root_name())
    return false;
  for (const auto& part : path)
    if (part.empty() || part == "." || part == "..")
      return false;
  const auto value = path.generic_string();
  return value.find('\\') == std::string::npos && value.find(':') == std::string::npos;
}
/** @brief Requires absent or regular-file evidence without following symlinks. */
bool EvidenceState(const fs::path& path, bool& present) {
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
bool Digest(std::string_view text) {
  if (text.size() != 64)
    return false;
  for (char ch : text)
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
      return false;
  return true;
}
bool Read(const fs::path& path, std::string& bytes) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream in(path, std::ios::binary);
  bytes.assign(std::istreambuf_iterator<char>(in), {});
  return in.good() || in.eof();
}
bool Exclusive(const fs::path& path, std::string_view bytes) {
#if defined(_WIN32)
  const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
    return false;
  DWORD count = 0;
  const bool written =
      bytes.size() <= MAXDWORD &&
      WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
      count == bytes.size();
  return CloseHandle(handle) && written;
#else
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
  if (fd < 0)
    return false;
  size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t count = write(fd, bytes.data() + offset, bytes.size() - offset);
    if (count <= 0) {
      close(fd);
      return false;
    }
    offset += static_cast<size_t>(count);
  }
  return close(fd) == 0;
#endif
}
std::string Inventory(std::string_view manifest) {
  constexpr std::string_view header = "levye-convert-backup-v2\n";
  if (!manifest.starts_with(header) || manifest.size() == header.size())
    return {};
  std::istringstream rows(std::string(manifest.substr(header.size())));
  std::set<std::string> paths;
  std::size_t count = 0;
  for (std::string row; std::getline(rows, row);) {
    std::istringstream fields(row);
    std::string path, before, after, extra;
    int existed = -1;
    if (!(fields >> std::quoted(path) >> existed >> before >> after) || (fields >> extra) ||
        (existed != 0 && existed != 1) || !Digest(after) ||
        (existed ? !Digest(before) : before != "-") || !SafeRecordPath(fs::path(path)) ||
        path.find("//") != std::string::npos ||
        path != fs::path(path).lexically_normal().generic_string() || !paths.insert(path).second)
      return {};
    for (const auto& existing : paths)
      if (existing != path &&
          (existing.starts_with(path + "/") || path.starts_with(existing + "/")))
        return {};
    ++count;
  }
  return count ? Levye::SHA256(manifest.substr(header.size())) : std::string{};
}
std::string Encode(const SemanticRecoveryIdentity& id) {
  std::ostringstream out;
  out << "levye-semantic-recovery-v1\n"
      << id.transaction << '\n'
      << std::quoted(id.root.generic_string()) << '\n'
      << id.manifestSha256 << '\n'
      << id.inventorySha256 << '\n'
      << id.migrationSha256 << '\n';
  return out.str();
}
bool Parse(const std::string& bytes, SemanticRecoveryIdentity& id) {
  std::istringstream in(bytes);
  std::string version, root;
  if (!std::getline(in, version) || version != "levye-semantic-recovery-v1" ||
      !std::getline(in, id.transaction) || !(in >> std::quoted(root)) || in.get() != '\n' ||
      !std::getline(in, id.manifestSha256) || !std::getline(in, id.inventorySha256) ||
      !std::getline(in, id.migrationSha256) || in.peek() != EOF)
    return false;
  id.root = root;
  return Digest(id.transaction) && Digest(id.manifestSha256) && Digest(id.inventorySha256) &&
         Digest(id.migrationSha256) && Encode(id) == bytes;
}
std::string Marker(const SemanticRecoveryIdentity& id, bool complete) {
  return std::string("levye-semantic-publication-v1\n") + (complete ? "complete\n" : "started\n") +
         id.transaction + '\n' + id.manifestSha256 + '\n' + id.metadataSha256 + '\n';
}
bool MarkerState(const fs::path& backup, const SemanticRecoveryIdentity& id, bool complete,
                 bool& present) {
  std::error_code ec;
  const auto path = backup / (complete ? "publication.complete" : "publication.started");
  if (!EvidenceState(path, present))
    return false;
  if (!present)
    return true;
  std::string bytes;
  return Read(path, bytes) && bytes == Marker(id, complete);
}
std::string RecoveryMarker(const SemanticRecoveryIdentity& id, bool complete) {
  return std::string("levye-semantic-recovery-marker-v1\n") +
         (complete ? "complete\n" : "started\n") + id.transaction + '\n' + id.manifestSha256 +
         '\n' + id.metadataSha256 + '\n';
}
bool RecoveryMarkerState(const fs::path& backup, const SemanticRecoveryIdentity& id, bool complete,
                         bool& present) {
  const auto path = backup / (complete ? "recovery.complete" : "recovery.started");
  if (!EvidenceState(path, present))
    return false;
  if (!present)
    return true;
  std::string bytes;
  return Read(path, bytes) && bytes == RecoveryMarker(id, complete);
}
std::string RollbackMarker(const SemanticRecoveryIdentity& id, bool complete) {
  return std::string("levye-semantic-rollback-marker-v1\n") +
         (complete ? "complete\n" : "started\n") + id.transaction + '\n' + id.manifestSha256 +
         '\n' + id.metadataSha256 + '\n';
}
bool RollbackMarkerState(const fs::path& backup, const SemanticRecoveryIdentity& id, bool complete,
                         bool& present) {
  const auto path =
      backup / (complete ? "semantic-rollback.complete" : "semantic-rollback.started");
  if (!EvidenceState(path, present))
    return false;
  if (!present)
    return true;
  std::string bytes;
  return Read(path, bytes) && bytes == RollbackMarker(id, complete);
}
}  // namespace
bool ReadSemanticRecoveryMetadata(const fs::path& backup, const fs::path& expectedRoot,
                                  SemanticRecoveryIdentity& result, std::string& error) {
  std::error_code ec;
  fs::path root;
  if (!SafeBackup(backup, expectedRoot, root)) {
    error = "Unsafe root or backup";
    return false;
  }
  std::string manifest, sidecar, metadata;
  if (!Read(backup / "manifest.txt", manifest) || !Read(backup / "manifest.sha256", sidecar) ||
      sidecar != Levye::SHA256(manifest) + "\n" || !Read(backup / "semantic.meta", metadata)) {
    error = "Missing or corrupt backup evidence";
    return false;
  }
  SemanticRecoveryIdentity parsed;
  if (!Parse(metadata, parsed) || parsed.root != root ||
      parsed.manifestSha256 != Levye::SHA256(manifest) ||
      parsed.inventorySha256 != Inventory(manifest)) {
    error = "Semantic metadata identity mismatch";
    return false;
  }
  parsed.metadataSha256 = Levye::SHA256(metadata);
  result = std::move(parsed);
  return true;
}
bool CreateSemanticRecoveryMetadata(const fs::path& backup, const fs::path& root,
                                    const std::string& migrationSha256,
                                    SemanticRecoveryIdentity& result, std::string& error,
                                    const std::string& ownerTransaction) {
  std::error_code ec;
  fs::path canonical;
  std::string manifest, sidecar;
  bool present = false;
  if (!SafeBackup(backup, root, canonical) || !EvidenceState(backup / "semantic.meta", present) ||
      present || !EvidenceState(backup / "manifest.txt", present) || !present ||
      !EvidenceState(backup / "manifest.sha256", present) || !present || !Digest(migrationSha256) ||
      !Read(backup / "manifest.txt", manifest) || !Read(backup / "manifest.sha256", sidecar) ||
      sidecar != Levye::SHA256(manifest) + "\n" || Inventory(manifest).empty() ||
      (!ownerTransaction.empty() && !Digest(ownerTransaction))) {
    error = "Invalid v2 backup or migration digest";
    return false;
  }
  std::random_device random;
  std::string seed;
  for (int i = 0; i < 8; ++i)
    seed += std::to_string(random()) + ":";
  SemanticRecoveryIdentity id;
  id.transaction = ownerTransaction.empty() ? Levye::SHA256(seed) : ownerTransaction;
  id.root = canonical;
  id.manifestSha256 = Levye::SHA256(manifest);
  id.inventorySha256 = Inventory(manifest);
  id.migrationSha256 = migrationSha256;
  const auto bytes = Encode(id);
  if (!Exclusive(backup / "semantic.meta", bytes)) {
    error = "Semantic metadata already exists or cannot be created";
    return false;
  }
  return ReadSemanticRecoveryMetadata(backup, root, result, error);
}
bool ReadSemanticPublicationMarkers(const fs::path& backup,
                                    const SemanticRecoveryIdentity& identity, bool& started,
                                    bool& completed, std::string& error) {
  SemanticRecoveryIdentity verified;
  if (!ReadSemanticRecoveryMetadata(backup, identity.root, verified, error) ||
      verified.metadataSha256 != identity.metadataSha256 ||
      verified.transaction != identity.transaction || verified.root != identity.root ||
      verified.manifestSha256 != identity.manifestSha256 ||
      verified.inventorySha256 != identity.inventorySha256 ||
      verified.migrationSha256 != identity.migrationSha256) {
    error = "Metadata identity mismatch";
    return false;
  }
  if (!MarkerState(backup, verified, false, started) ||
      !MarkerState(backup, verified, true, completed) || (completed && !started)) {
    error = "Invalid publication marker evidence";
    return false;
  }
  return true;
}
bool WriteSemanticPublicationMarker(const fs::path& backup,
                                    const SemanticRecoveryIdentity& identity, bool complete,
                                    std::string& error, const std::function<void()>& afterCreate) {
  bool started = false, completed = false;
  if (!ReadSemanticPublicationMarkers(backup, identity, started, completed, error))
    return false;
  if (complete && !started) {
    error = "Completion requires valid start";
    return false;
  }
  if (complete ? completed : started) {
    error = "Publication marker already exists";
    return false;
  }
  if (!Exclusive(backup / (complete ? "publication.complete" : "publication.started"),
                 Marker(identity, complete))) {
    error = "Cannot create exclusive publication marker";
    return false;
  }
  if (afterCreate)
    afterCreate();
  return ReadSemanticPublicationMarkers(backup, identity, started, completed, error);
}
bool ReadSemanticRecoveryMarkers(const fs::path& backup, const SemanticRecoveryIdentity& identity,
                                 bool& started, bool& completed, std::string& error) {
  started = false;
  completed = false;
  bool publicationStarted = false, publicationCompleted = false;
  if (!ReadSemanticPublicationMarkers(backup, identity, publicationStarted, publicationCompleted,
                                      error) ||
      !publicationStarted || publicationCompleted) {
    error = "Recovery requires valid incomplete semantic publication";
    return false;
  }
  bool rollbackStarted = false, rollbackCompleted = false;
  bool semanticRollbackStarted = false, semanticRollbackCompleted = false;
  if (!EvidenceState(backup / "semantic-rollback.started", semanticRollbackStarted) ||
      !EvidenceState(backup / "semantic-rollback.complete", semanticRollbackCompleted) ||
      semanticRollbackStarted || semanticRollbackCompleted ||
      !EvidenceState(backup / "rollback.started", rollbackStarted) ||
      !EvidenceState(backup / "rollback.complete", rollbackCompleted) || rollbackStarted ||
      rollbackCompleted) {
    error = "Legacy rollback evidence prevents semantic recovery markers";
    return false;
  }
  if (!RecoveryMarkerState(backup, identity, false, started) ||
      !RecoveryMarkerState(backup, identity, true, completed) || (completed && !started)) {
    error = "Invalid semantic recovery marker evidence";
    return false;
  }
  return true;
}
bool WriteSemanticRecoveryMarker(const fs::path& backup, const SemanticRecoveryIdentity& identity,
                                 bool complete, std::string& error,
                                 const std::function<void()>& afterCreate) {
  bool started = false, completed = false;
  if (!ReadSemanticRecoveryMarkers(backup, identity, started, completed, error))
    return false;
  if (complete && !started) {
    error = "Recovery completion requires valid recovery start";
    return false;
  }
  if (complete ? completed : started) {
    error = "Semantic recovery marker already exists";
    return false;
  }
  if (!Exclusive(backup / (complete ? "recovery.complete" : "recovery.started"),
                 RecoveryMarker(identity, complete))) {
    error = "Cannot create exclusive semantic recovery marker";
    return false;
  }
  if (afterCreate)
    afterCreate();
  return ReadSemanticRecoveryMarkers(backup, identity, started, completed, error);
}
bool ReadSemanticRollbackMarkers(const fs::path& backup, const SemanticRecoveryIdentity& identity,
                                 bool& started, bool& completed, std::string& error) {
  started = completed = false;
  bool publicationStarted = false, publicationCompleted = false;
  if (!ReadSemanticPublicationMarkers(backup, identity, publicationStarted, publicationCompleted,
                                      error) ||
      !publicationStarted || !publicationCompleted) {
    error = "Semantic rollback requires completed publication";
    return false;
  }
  const auto owner = Levye::ClassifyBackupOwnership(identity.root, backup);
  if (owner.state != Levye::BackupOwnershipState::SemanticOwned ||
      owner.transaction != identity.transaction ||
      owner.manifestSha256 != identity.manifestSha256) {
    error = "Semantic rollback owner identity is invalid";
    return false;
  }
  bool recoveryStarted = false, recoveryCompleted = false;
  bool legacyStarted = false, legacyCompleted = false;
  if (!EvidenceState(backup / "recovery.started", recoveryStarted) ||
      !EvidenceState(backup / "recovery.complete", recoveryCompleted) || recoveryStarted ||
      recoveryCompleted || !EvidenceState(backup / "rollback.started", legacyStarted) ||
      !EvidenceState(backup / "rollback.complete", legacyCompleted) || legacyStarted ||
      legacyCompleted || !RollbackMarkerState(backup, identity, false, started) ||
      !RollbackMarkerState(backup, identity, true, completed) || (completed && !started)) {
    error = "Invalid or conflicting semantic rollback evidence";
    return false;
  }
  return true;
}
bool WriteSemanticRollbackMarker(const fs::path& backup, const SemanticRecoveryIdentity& identity,
                                 bool complete, std::string& error,
                                 const std::function<void()>& afterCreate) {
  bool started = false, completed = false;
  if (!ReadSemanticRollbackMarkers(backup, identity, started, completed, error))
    return false;
  if ((complete && !started) || (complete ? completed : started)) {
    error = "Semantic rollback marker order or exclusivity violation";
    return false;
  }
  if (!Exclusive(backup / (complete ? "semantic-rollback.complete" : "semantic-rollback.started"),
                 RollbackMarker(identity, complete))) {
    error = "Cannot exclusively create semantic rollback marker";
    return false;
  }
  if (afterCreate)
    afterCreate();
  return ReadSemanticRollbackMarkers(backup, identity, started, completed, error) &&
         (complete ? completed : started);
}
}  // namespace LevyeCLI
