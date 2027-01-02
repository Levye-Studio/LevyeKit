#include "ConversionBackup.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

#include "SHA256.hpp"
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace Levye {
namespace {
namespace fs = std::filesystem;

/** @brief One planned output and its before/after content fingerprints. */
struct Record {
  fs::path relative;
  bool existed = false;
  std::string before;
  std::string after;
};

using BackupCandidate = std::pair<std::uint64_t, fs::path>;

bool BackupNumber(std::string_view name, std::uint64_t& number) {
  constexpr std::string_view base = ".levye-convert-backup";
  if (name == base) {
    number = 1;
    return true;
  }
  if (!name.starts_with(base) || name.size() <= base.size() + 1 || name[base.size()] != '-')
    return false;
  const auto suffix = name.substr(base.size() + 1);
  const auto [end, error] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), number);
  return error == std::errc{} && end == suffix.data() + suffix.size() && number >= 2 &&
         std::to_string(number) == suffix;
}

/** @brief Finds numbered backups even when earlier suffixes are missing.
 * @return False only when directory enumeration fails; candidate integrity is checked later.
 */
bool DiscoverBackups(const fs::path& root, std::vector<BackupCandidate>& candidates,
                     std::string& error) {
  std::error_code ec;
  for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
    const auto name = it->path().filename().string();
    std::uint64_t number = 0;
    if (BackupNumber(name, number))
      candidates.emplace_back(number, it->path());
  }
  if (ec) {
    error = "Cannot inspect conversion backup directories: " + ec.message();
    return false;
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const BackupCandidate& a, const BackupCandidate& b) { return a.first > b.first; });
  return true;
}

bool ReadRegular(const fs::path& path, std::string& result) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  result.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}

bool WriteRegular(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out)
    return false;
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close();
  return out.good();
}

bool SafeRelative(const fs::path& path) {
  if (path.empty() || path.is_absolute())
    return false;
  for (const auto& part : path)
    if (part == "." || part == ".." || part.empty())
      return false;
  return true;
}

bool NoSymlinkComponents(const fs::path& root, const fs::path& relative) {
  fs::path current = root;
  for (const auto& part : relative) {
    current /= part;
    std::error_code ec;
    if (fs::is_symlink(fs::symlink_status(current, ec)) ||
        (ec && ec != std::errc::no_such_file_or_directory))
      return false;
  }
  return true;
}

bool ValidDigest(const std::string& digest) {
  if (digest.size() != 64)
    return false;
  for (char c : digest)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  return true;
}

/** @brief Reads the v2 manifest only after verifying its own SHA-256 sidecar. */
bool ReadManifest(const fs::path& backup, std::vector<Record>& records) {
  std::string manifest, expected;
  if (!ReadRegular(backup / "manifest.txt", manifest) ||
      !ReadRegular(backup / "manifest.sha256", expected) || expected != SHA256(manifest) + "\n")
    return false;
  std::istringstream in(manifest);
  std::string header;
  if (!(in >> header) || header != "levye-convert-backup-v2")
    return false;
  std::set<fs::path> seen;
  while (in >> std::ws && !in.eof()) {
    Record record;
    std::string relative;
    if (!(in >> std::quoted(relative) >> record.existed >> record.before >> record.after))
      return false;
    record.relative = relative;
    if (!SafeRelative(record.relative) || !seen.insert(record.relative).second ||
        !ValidDigest(record.after) ||
        (record.existed ? !ValidDigest(record.before) : record.before != "-"))
      return false;
    records.push_back(std::move(record));
  }
  return !in.bad() && !records.empty();
}

bool ReadState(const fs::path& backup, bool& started, bool& complete) {
  std::error_code ec;
  const auto startPath = backup / "rollback.started";
  const auto completePath = backup / "rollback.complete";
  started = fs::exists(startPath, ec) && !ec;
  ec.clear();
  complete = fs::exists(completePath, ec) && !ec;
  if (ec || (complete && !started))
    return false;
  std::string marker;
  if (started && (!ReadRegular(startPath, marker) || marker != "levye-convert-rollback-v1\n"))
    return false;
  if (complete && (!ReadRegular(completePath, marker) || marker != "levye-convert-rollback-v1\n"))
    return false;
  return true;
}

/** @brief Rejects unsafe backup paths and originals that no longer match the manifest. */
bool ReadValidBackup(const fs::path& backup, std::vector<Record>& records, bool& started,
                     bool& complete) {
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(backup, ec)) || ec ||
      !NoSymlinkComponents(backup, "manifest.txt") ||
      !NoSymlinkComponents(backup, "manifest.sha256") || !ReadManifest(backup, records) ||
      !ReadState(backup, started, complete))
    return false;
  for (const auto& record : records) {
    if (!record.existed)
      continue;
    std::string original;
    if (!NoSymlinkComponents(backup, fs::path("original") / record.relative) ||
        !ReadRegular(backup / "original" / record.relative, original) ||
        SHA256(original) != record.before)
      return false;
  }
  return true;
}

/** @brief Checks that an already completed rollback still matches its original files. */
bool CompletedRollbackMatches(const fs::path& root, const std::vector<Record>& records) {
  for (const auto& record : records) {
    if (!NoSymlinkComponents(root, record.relative))
      return false;
    const auto output = root / record.relative;
    std::string current;
    const bool present = ReadRegular(output, current);
    if (record.existed) {
      if (!present || SHA256(current) != record.before)
        return false;
    } else if (present || fs::exists(output)) {
      return false;
    }
  }
  return true;
}

bool Marker(const fs::path& path) {
  std::error_code ec;
  if (fs::exists(path, ec) || ec)
    return false;
  return WriteRegular(path, "levye-convert-rollback-v1\n");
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
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
  if (fd < 0)
    return false;
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count = write(fd, bytes.data() + offset, bytes.size() - offset);
    if (count <= 0) {
      close(fd);
      return false;
    }
    offset += static_cast<std::size_t>(count);
  }
  return close(fd) == 0;
#endif
}

std::string Intent(BackupOwner owner, const std::string& transaction, const fs::path& root,
                   const fs::path& backup) {
  std::ostringstream out;
  out << "levye-backup-owner-intent-v1\n"
      << (owner == BackupOwner::Strict ? "strict" : "semantic") << '\n'
      << transaction << '\n'
      << std::quoted(root.generic_string()) << '\n'
      << std::quoted(backup.generic_string()) << '\n';
  return out.str();
}

std::string Completion(const std::string& transaction, const std::string& manifest,
                       const std::string& intent) {
  return "levye-backup-owner-complete-v1\n" + transaction + '\n' + SHA256(manifest) + '\n' +
         SHA256(intent) + '\n';
}

bool SafeBackupIdentity(const fs::path& trustedRoot, const fs::path& backup, fs::path& root,
                        fs::path& selected) {
  std::error_code ec;
  if (!fs::is_directory(fs::symlink_status(trustedRoot, ec)) || ec ||
      !fs::is_directory(fs::symlink_status(backup, ec)) || ec)
    return false;
  root = fs::canonical(trustedRoot, ec);
  if (ec || root != trustedRoot.lexically_normal() ||
      backup.parent_path().lexically_normal() != root ||
      fs::canonical(backup.parent_path(), ec) != root || ec)
    return false;
  selected = root / backup.filename();
  std::uint64_t number = 0;
  return BackupNumber(backup.filename().string(), number) &&
         fs::canonical(backup, ec) == selected && !ec;
}

bool ParseIntent(const std::string& bytes, BackupOwner& owner, std::string& transaction,
                 fs::path& root, fs::path& backup) {
  std::istringstream in(bytes);
  std::string version, kind, rootText, backupText;
  if (!std::getline(in, version) || version != "levye-backup-owner-intent-v1" ||
      !std::getline(in, kind) || (kind != "strict" && kind != "semantic") ||
      !std::getline(in, transaction) || !ValidDigest(transaction) ||
      !(in >> std::quoted(rootText)) || in.get() != '\n' || !(in >> std::quoted(backupText)) ||
      in.get() != '\n' || in.peek() != EOF)
    return false;
  owner = kind == "strict" ? BackupOwner::Strict : BackupOwner::Semantic;
  root = rootText;
  backup = backupText;
  return Intent(owner, transaction, root, backup) == bytes;
}

bool ParseCompletion(const std::string& bytes, const std::string& transaction,
                     const std::string& manifest, const std::string& intent) {
  return bytes == Completion(transaction, manifest, intent);
}

}  // namespace

BackupOwnershipResult ClassifyBackupOwnership(const fs::path& trustedRoot, const fs::path& backup) {
  fs::path root, selected;
  if (!SafeBackupIdentity(trustedRoot, backup, root, selected))
    return {BackupOwnershipState::Invalid, {}, {}, "Unsafe root or backup identity"};
  auto presence = [&](const fs::path& path, bool& exists) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory) {
      exists = false;
      return true;
    }
    if (ec || !fs::is_regular_file(status))
      return false;
    exists = true;
    return true;
  };
  bool intentPresent = false, completePresent = false, semanticPresent = false;
  bool publicationStarted = false, publicationComplete = false;
  bool recoveryStarted = false, recoveryComplete = false;
  bool rollbackStarted = false, rollbackComplete = false;
  bool semanticRollbackStarted = false, semanticRollbackComplete = false;
  if (!presence(backup / "owner.intent", intentPresent) ||
      !presence(backup / "owner.complete", completePresent) ||
      !presence(backup / "semantic.meta", semanticPresent) ||
      !presence(backup / "publication.started", publicationStarted) ||
      !presence(backup / "publication.complete", publicationComplete) ||
      !presence(backup / "recovery.started", recoveryStarted) ||
      !presence(backup / "recovery.complete", recoveryComplete) ||
      !presence(backup / "rollback.started", rollbackStarted) ||
      !presence(backup / "rollback.complete", rollbackComplete) ||
      !presence(backup / "semantic-rollback.started", semanticRollbackStarted) ||
      !presence(backup / "semantic-rollback.complete", semanticRollbackComplete))
    return {BackupOwnershipState::Invalid, {}, {}, "Unsafe ownership evidence object"};
  // Unknown owner records are ambiguous, not ignorable alternate claims.
  std::error_code ec;
  for (fs::directory_iterator it(backup, ec), end; !ec && it != end; it.increment(ec)) {
    const auto name = it->path().filename().string();
    if (name.starts_with("owner.") && name != "owner.intent" && name != "owner.complete")
      return {BackupOwnershipState::Ambiguous, {}, {}, "Additional ownership record"};
  }
  if (ec)
    return {BackupOwnershipState::Invalid, {}, {}, "Cannot inspect backup ownership"};
  const bool publicationPresent = publicationStarted || publicationComplete;
  const bool recoveryPresent = recoveryStarted || recoveryComplete;
  const bool semanticRollbackPresent = semanticRollbackStarted || semanticRollbackComplete;
  const bool semanticEvidence =
      semanticPresent || publicationPresent || recoveryPresent || semanticRollbackPresent;
  if (rollbackStarted || rollbackComplete) {
    std::string marker;
    if ((rollbackComplete && !rollbackStarted) ||
        (rollbackStarted && (!ReadRegular(backup / "rollback.started", marker) ||
                             marker != "levye-convert-rollback-v1\n")) ||
        (rollbackComplete && (!ReadRegular(backup / "rollback.complete", marker) ||
                              marker != "levye-convert-rollback-v1\n")))
      return {BackupOwnershipState::Invalid, {}, {}, "Invalid rollback marker"};
  }
  std::vector<Record> records;
  const bool manifestValid = ReadManifest(backup, records);
  if (manifestValid) {
    std::set<std::string> names, folded;
    for (const auto& record : records) {
      const auto path = record.relative.generic_string();
      if (path != record.relative.lexically_normal().generic_string() ||
          path.find("//") != std::string::npos || path.find('\\') != std::string::npos ||
          path.find(':') != std::string::npos ||
          !NoSymlinkComponents(backup, fs::path("original") / record.relative) ||
          !names.insert(path).second)
        return {BackupOwnershipState::Invalid, {}, {}, "Unsafe v2 record path"};
      std::string lower = path;
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
      if (!folded.insert(lower).second)
        return {BackupOwnershipState::Ambiguous, {}, {}, "Aliased v2 record paths"};
      for (const auto& other : folded)
        if (other != lower && (other.starts_with(lower + "/") || lower.starts_with(other + "/")))
          return {BackupOwnershipState::Ambiguous, {}, {}, "Conflicting v2 record paths"};
    }
  }
  if (!intentPresent && !completePresent) {
    if (semanticEvidence)
      return {BackupOwnershipState::Ambiguous, {}, {}, "Unmarked backup has semantic evidence"};
    bool manifestPresent = false, sidecarPresent = false;
    if (!presence(backup / "manifest.txt", manifestPresent) ||
        !presence(backup / "manifest.sha256", sidecarPresent))
      return {BackupOwnershipState::Invalid, {}, {}, "Unsafe v2 evidence object"};
    if (!manifestValid && (manifestPresent || sidecarPresent))
      return {BackupOwnershipState::Invalid, {}, {}, "Unmarked v2 evidence is corrupt"};
    return {manifestValid ? BackupOwnershipState::LegacyUnmarked : BackupOwnershipState::Incomplete,
            {},
            {},
            manifestValid ? "Unmarked v2 backup" : "No complete v2 evidence"};
  }
  if (!intentPresent)
    return {BackupOwnershipState::Invalid, {}, {}, "Completion without owner intent"};
  std::string intentBytes;
  BackupOwner owner;
  std::string transaction;
  fs::path recordedRoot, recordedBackup;
  if (!ReadRegular(backup / "owner.intent", intentBytes) ||
      !ParseIntent(intentBytes, owner, transaction, recordedRoot, recordedBackup) ||
      recordedRoot != root || recordedBackup != selected)
    return {BackupOwnershipState::Invalid, {}, {}, "Invalid owner intent identity"};
  if (owner == BackupOwner::Strict && semanticEvidence)
    return {
        BackupOwnershipState::Ambiguous, {}, {}, "Strict owner conflicts with semantic evidence"};
  if (!completePresent)
    return {BackupOwnershipState::Incomplete, transaction, {}, "Owner completion missing"};
  if (!manifestValid)
    return {BackupOwnershipState::Invalid, transaction, {}, "V2 manifest is invalid"};
  std::string manifest, completeBytes;
  if (!ReadRegular(backup / "manifest.txt", manifest) ||
      !ReadRegular(backup / "owner.complete", completeBytes) ||
      !ParseCompletion(completeBytes, transaction, manifest, intentBytes))
    return {BackupOwnershipState::Invalid, transaction, {}, "Owner completion mismatch"};
  if (owner == BackupOwner::Semantic && semanticPresent) {
    std::string metadata, version, metadataTransaction, metadataRoot, metadataManifest;
    std::string inventoryDigest, migrationDigest;
    std::istringstream in;
    if (!ReadRegular(backup / "semantic.meta", metadata))
      return {BackupOwnershipState::Invalid, transaction, {}, "Unreadable semantic metadata"};
    in.str(metadata);
    if (!std::getline(in, version) || version != "levye-semantic-recovery-v1" ||
        !std::getline(in, metadataTransaction) || !(in >> std::quoted(metadataRoot)) ||
        in.get() != '\n' || !std::getline(in, metadataManifest) ||
        !std::getline(in, inventoryDigest) || !std::getline(in, migrationDigest) ||
        in.peek() != EOF || !ValidDigest(inventoryDigest) || !ValidDigest(migrationDigest) ||
        metadataTransaction != transaction || metadataRoot != root.generic_string() ||
        metadataManifest != SHA256(manifest) ||
        inventoryDigest != SHA256(std::string_view(manifest).substr(
                               std::string_view("levye-convert-backup-v2\n").size())))
      return {
          BackupOwnershipState::Invalid, transaction, {}, "Semantic identity disagrees with owner"};
    std::ostringstream canonicalMetadata;
    canonicalMetadata << "levye-semantic-recovery-v1\n"
                      << metadataTransaction << '\n'
                      << std::quoted(metadataRoot) << '\n'
                      << metadataManifest << '\n'
                      << inventoryDigest << '\n'
                      << migrationDigest << '\n';
    if (canonicalMetadata.str() != metadata)
      return {BackupOwnershipState::Invalid,
              transaction,
              {},
              "Semantic metadata encoding is noncanonical"};
    const auto metadataDigest = SHA256(metadata);
    auto markerMatches = [&](const char* name, const char* version, const char* phase,
                             bool present) {
      if (!present)
        return true;
      std::string actual;
      const std::string expected = std::string(version) + '\n' + phase + '\n' + transaction + '\n' +
                                   SHA256(manifest) + '\n' + metadataDigest + '\n';
      return ReadRegular(backup / name, actual) && actual == expected;
    };
    if (!markerMatches("publication.started", "levye-semantic-publication-v1", "started",
                       publicationStarted) ||
        !markerMatches("publication.complete", "levye-semantic-publication-v1", "complete",
                       publicationComplete) ||
        !markerMatches("recovery.started", "levye-semantic-recovery-marker-v1", "started",
                       recoveryStarted) ||
        !markerMatches("recovery.complete", "levye-semantic-recovery-marker-v1", "complete",
                       recoveryComplete) ||
        !markerMatches("semantic-rollback.started", "levye-semantic-rollback-marker-v1", "started",
                       semanticRollbackStarted) ||
        !markerMatches("semantic-rollback.complete", "levye-semantic-rollback-marker-v1",
                       "complete", semanticRollbackComplete) ||
        (publicationComplete && !publicationStarted) || (recoveryComplete && !recoveryStarted) ||
        (recoveryPresent && (!publicationStarted || publicationComplete)) ||
        (semanticRollbackComplete && !semanticRollbackStarted) ||
        (semanticRollbackPresent &&
         (!publicationComplete || recoveryPresent || rollbackStarted || rollbackComplete)))
      return {BackupOwnershipState::Invalid, transaction, {}, "Invalid semantic marker evidence"};
  }
  if (owner == BackupOwner::Semantic && !semanticPresent &&
      (publicationPresent || recoveryPresent || semanticRollbackPresent))
    return {BackupOwnershipState::Invalid, transaction, {}, "Semantic marker has no metadata"};
  if (owner == BackupOwner::Semantic && (rollbackStarted || rollbackComplete))
    return {BackupOwnershipState::Ambiguous, transaction, SHA256(manifest),
            "Semantic owner conflicts with strict rollback evidence"};
  return {owner == BackupOwner::Strict ? BackupOwnershipState::StrictOwned
                                       : BackupOwnershipState::SemanticOwned,
          transaction,
          SHA256(manifest),
          {}};
}

bool SaveConversionBackup(const fs::path& root, const std::vector<PendingFile>& files,
                          fs::path& backup, std::string& error, BackupOwner owner) {
  std::vector<BackupCandidate> candidates;
  if (!DiscoverBackups(root, candidates, error))
    return false;
  if (!candidates.empty() &&
      candidates.front().first == std::numeric_limits<std::uint64_t>::max()) {
    error = "Conversion backup numbering is exhausted.";
    return false;
  }
  // Choose above the highest observed suffix, then retry creation to avoid name collisions.
  std::uint64_t number = candidates.empty() ? 1 : candidates.front().first + 1;
  std::error_code ec;
  for (;;) {
    backup = root / (number == 1 ? ".levye-convert-backup"
                                 : ".levye-convert-backup-" + std::to_string(number));
    ec.clear();
    if (fs::create_directory(backup, ec))
      break;
    if ((ec && ec != std::errc::file_exists) ||
        number == std::numeric_limits<std::uint64_t>::max()) {
      error = "Cannot create conversion backup: " + backup.string() + ": " + ec.message();
      backup.clear();
      return false;
    }
    ++number;
  }
  fs::path canonicalRoot, canonicalBackup;
  if (!SafeBackupIdentity(root, backup, canonicalRoot, canonicalBackup)) {
    error = "Unsafe new backup identity";
    return false;
  }
  std::random_device random;
  std::string seed;
  for (int i = 0; i < 8; ++i)
    seed += std::to_string(random()) + ':';
  const auto transaction = SHA256(seed);
  const auto intent = Intent(owner, transaction, canonicalRoot, canonicalBackup);
  if (!Exclusive(backup / "owner.intent", intent) || !ReadRegular(backup / "owner.intent", seed) ||
      seed != intent) {
    error = "Cannot establish backup owner intent";
    return false;
  }
  std::ostringstream manifest;
  manifest << "levye-convert-backup-v2\n";
  for (const auto& file : files) {
    const fs::path relative = file.path.lexically_relative(root);
    if (!SafeRelative(relative)) {
      error = "Unsafe conversion output: " + file.path.string();
      return false;
    }
    std::string original;
    const bool existed = fs::exists(file.path);
    if (existed) {
      if (!ReadRegular(file.path, original)) {
        error = "Cannot read original conversion file: " + file.path.string();
        return false;
      }
      const auto saved = backup / "original" / relative;
      fs::create_directories(saved.parent_path(), ec);
      if (ec || !fs::copy_file(file.path, saved, fs::copy_options::none, ec) || ec) {
        error = "Cannot back up conversion file: " + file.path.string();
        return false;
      }
    }
    manifest << std::quoted(relative.generic_string()) << ' ' << existed << ' '
             << (existed ? SHA256(original) : "-") << ' ' << SHA256(file.content) << '\n';
  }
  const auto text = manifest.str();
  if (!WriteRegular(backup / "manifest.txt", text) ||
      !WriteRegular(backup / "manifest.sha256", SHA256(text) + "\n")) {
    error = "Cannot write conversion backup manifest.";
    return false;
  }
  std::vector<Record> verifiedRecords;
  std::string verifiedManifest, verifiedIntent, verifiedCompletion;
  const auto completion = Completion(transaction, text, intent);
  if (!ReadManifest(backup, verifiedRecords) ||
      !ReadRegular(backup / "manifest.txt", verifiedManifest) || verifiedManifest != text ||
      !ReadRegular(backup / "owner.intent", verifiedIntent) || verifiedIntent != intent ||
      !Exclusive(backup / "owner.complete", completion) ||
      !ReadRegular(backup / "owner.complete", verifiedCompletion) ||
      verifiedCompletion != completion) {
    error = "Cannot finalize verified backup ownership";
    return false;
  }
  return true;
}

bool SelectRollbackRoute(const fs::path& root, fs::path& selectedBackup,
                         BackupOwnershipState& owner, std::string& error) {
  selectedBackup.clear();
  std::error_code ec;
  if (fs::is_symlink(fs::symlink_status(root, ec)) || ec) {
    error = "Project root is a symlink or cannot be inspected.";
    return false;
  }
  const auto projectRoot = fs::canonical(root, ec);
  if (ec || !fs::is_directory(projectRoot)) {
    error = "Project root is missing or unsafe.";
    return false;
  }
  std::vector<BackupCandidate> candidates;
  if (!DiscoverBackups(projectRoot, candidates, error))
    return false;
  bool completedStrict = false;
  for (const auto& candidate : candidates) {
    const auto ownership = ClassifyBackupOwnership(projectRoot, candidate.second);
    if (ownership.state == BackupOwnershipState::SemanticOwned) {
      selectedBackup = candidate.second;
      owner = ownership.state;
      return true;
    }
    if (ownership.state != BackupOwnershipState::StrictOwned &&
        ownership.state != BackupOwnershipState::LegacyUnmarked) {
      error = "Backup ownership is incomplete, invalid or ambiguous: " + candidate.second.string() +
              ": " + ownership.reason;
      return false;
    }
    std::vector<Record> records;
    bool started = false, complete = false;
    if (!ReadValidBackup(candidate.second, records, started, complete)) {
      error = "Conversion backup evidence is invalid: " + candidate.second.string();
      return false;
    }
    if (complete) {
      completedStrict = true;
      continue;
    }
    selectedBackup = candidate.second;
    owner = ownership.state;
    return true;
  }
  if (completedStrict) {
    owner = BackupOwnershipState::StrictOwned;
    return true;
  }
  error = "No valid, active conversion backup was found.";
  return false;
}

bool RollbackConversion(const fs::path& root, std::string& error) {
  std::error_code ec;
  if (fs::is_symlink(fs::symlink_status(root, ec)) || ec) {
    error = "Project root is a symlink or cannot be inspected.";
    return false;
  }
  const fs::path projectRoot = fs::canonical(root, ec);
  if (ec || !fs::is_directory(projectRoot)) {
    error = "Project root is missing or unsafe.";
    return false;
  }
  std::vector<BackupCandidate> candidates;
  if (!DiscoverBackups(projectRoot, candidates, error))
    return false;
  std::vector<Record> records;
  std::vector<Record> completedRecords;
  bool started = false;
  bool found = false, completed = false;
  fs::path backup;
  // A completed strict rollback is only an idempotency check. Never cross an
  // uncertain or semantic-owned backup to select an older strict transaction.
  for (const auto& candidate : candidates) {
    const auto ownership = ClassifyBackupOwnership(projectRoot, candidate.second);
    if (ownership.state == BackupOwnershipState::SemanticOwned) {
      error = "Semantic backup requires explicit semantic recovery: " + candidate.second.string();
      return false;
    }
    if (ownership.state != BackupOwnershipState::StrictOwned &&
        ownership.state != BackupOwnershipState::LegacyUnmarked) {
      error = "Backup ownership is incomplete, invalid or ambiguous: " + candidate.second.string() +
              ": " + ownership.reason;
      return false;
    }
    std::vector<Record> candidateRecords;
    bool candidateStarted = false, candidateComplete = false;
    if (!ReadValidBackup(candidate.second, candidateRecords, candidateStarted, candidateComplete)) {
      error = "Conversion backup evidence is invalid: " + candidate.second.string();
      return false;
    }
    if (candidateComplete) {
      if (!completed)
        completedRecords = std::move(candidateRecords);
      completed = true;
      continue;
    }
    backup = candidate.second;
    records = std::move(candidateRecords);
    started = candidateStarted;
    found = true;
    break;
  }
  if (!found) {
    if (completed) {
      if (CompletedRollbackMatches(projectRoot, completedRecords))
        return true;
      error = "Project differs from the completed conversion rollback.";
      return false;
    }
    error = "No valid, active conversion backup was found.";
    return false;
  }

  std::vector<PendingFile> restores;
  std::vector<fs::path> removals;
  // Check every destination before changing any file. After a started rollback,
  // original hashes and absent generated files also represent recoverable progress.
  for (const auto& record : records) {
    const auto output = projectRoot / record.relative;
    if (!NoSymlinkComponents(projectRoot, record.relative)) {
      error = "Unsafe converted path: " + output.string();
      return false;
    }
    std::string current;
    const bool present = ReadRegular(output, current);
    if (!present && fs::exists(output)) {
      error = "Cannot read converted file: " + output.string();
      return false;
    }
    if (record.existed) {
      std::string original;
      if (!NoSymlinkComponents(backup, fs::path("original") / record.relative) ||
          !ReadRegular(backup / "original" / record.relative, original) ||
          SHA256(original) != record.before) {
        error = "Conversion backup changed: " + record.relative.string();
        return false;
      }
      if (present && SHA256(current) == record.before && started)
        continue;
      if ((present && SHA256(current) == record.after) || (!present && started))
        restores.push_back({output, std::move(original), true});
      else {
        error = "Converted file changed or is missing; refusing rollback: " + output.string();
        return false;
      }
    } else {
      if (present && SHA256(current) == record.after)
        removals.push_back(output);
      else if (present || !started) {
        error = "Generated file changed or is missing; refusing rollback: " + output.string();
        return false;
      }
    }
  }
  if (!started && !Marker(backup / "rollback.started")) {
    error = "Cannot record rollback start; no files changed.";
    return false;
  }
  // The start marker permits recovery if restoration or removal is interrupted.
  if (!restores.empty() && !CommitFiles(projectRoot, restores, error))
    return false;
  for (const auto& output : removals) {
    std::string current;
    const auto relative = output.lexically_relative(projectRoot);
    if (!NoSymlinkComponents(projectRoot, relative)) {
      error = "Generated path changed during rollback: " + output.string();
      return false;
    }
    if (!ReadRegular(output, current))
      continue;
    const auto it = std::find_if(records.begin(), records.end(),
                                 [&](const Record& record) { return record.relative == relative; });
    if (it == records.end() || SHA256(current) != it->after) {
      error = "Generated file changed during rollback: " + output.string();
      return false;
    }
    ec.clear();
    if (!fs::remove(output, ec) || ec) {
      error = "Cannot remove generated file during rollback: " + output.string();
      return false;
    }
  }
  if (!Marker(backup / "rollback.complete")) {
    error = "Files restored, but could not record rollback completion.";
    return false;
  }
  return true;
}
}  // namespace Levye
