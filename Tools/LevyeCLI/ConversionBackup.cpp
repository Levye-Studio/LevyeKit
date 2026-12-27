#include "ConversionBackup.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

#include "SHA256.hpp"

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

}  // namespace

bool SaveConversionBackup(const fs::path& root, const std::vector<PendingFile>& files,
                          fs::path& backup, std::string& error) {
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
  return true;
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
  // A valid completed backup is only an idempotency check. Search older entries for
  // the latest active conversion, skipping corrupt entries without trusting their contents.
  for (const auto& candidate : candidates) {
    std::vector<Record> candidateRecords;
    bool candidateStarted = false, candidateComplete = false;
    if (!ReadValidBackup(candidate.second, candidateRecords, candidateStarted, candidateComplete)) {
      std::cerr << "[Levye] Warning: Ignoring invalid conversion backup: " << candidate.second
                << '\n';
      continue;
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
