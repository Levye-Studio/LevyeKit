#include "SemanticFileInventory.hpp"
#include "MigrationSourceGenerator.hpp"
#include "ConversionBackup.hpp"
#include "SHA256.hpp"
#include "SemanticRecoveryMetadata.hpp"
#include "SemanticRecoveryClassifier.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <set>
#include <sstream>
namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
/** @brief Rejects path traversal and symlink components. */
bool SafePath(const fs::path& root, const fs::path& relative) {
  if (relative.empty() || relative.is_absolute())
    return false;
  fs::path current = root;
  for (const auto& part : relative) {
    if (part == "." || part == "..")
      return false;
    current /= part;
    std::error_code error;
    const auto status = fs::symlink_status(current, error);
    if (error && error != std::errc::no_such_file_or_directory)
      return false;
    if (!error && fs::is_symlink(status))
      return false;
  }
  return true;
}
/** @brief Reads exact bytes of a regular generated file. */
bool Read(const fs::path& path, std::string& bytes) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return false;
  bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return !input.bad();
}
}  // namespace
SemanticFileInventory BuildSemanticFileInventory(const fs::path& originalRoot,
                                                 const fs::path& generatedRoot) {
  SemanticFileInventory result;
  auto fail = [&](std::string reason) {
    result.error = std::move(reason);
    result.writes.clear();
    result.preserved.clear();
    return result;
  };
  std::error_code error;
  if (!originalRoot.is_absolute() || !generatedRoot.is_absolute() ||
      !fs::is_directory(fs::symlink_status(originalRoot, error)) || error ||
      !fs::is_directory(fs::symlink_status(generatedRoot, error)) || error)
    return fail("Original or generated project root is unsafe");
  std::set<fs::path> seen;
  for (fs::recursive_directory_iterator entry(generatedRoot, error), end; entry != end && !error;
       entry.increment(error)) {
    const auto relative = entry->path().lexically_relative(generatedRoot);
    if (!SafePath(generatedRoot, relative) || !SafePath(originalRoot, relative))
      return fail("Unsafe generated or destination path: " + relative.string());
    if (entry->is_directory(error))
      continue;
    if (error || !entry->is_regular_file(error) || error || !seen.insert(relative).second)
      return fail("Unsupported or duplicate generated entry: " + relative.string());
    std::string content;
    if (!Read(entry->path(), content))
      return fail("Cannot read generated file: " + relative.string());
    const auto destination = originalRoot / relative;
    error.clear();
    const auto status = fs::symlink_status(destination, error);
    if (!error) {
      if (!fs::is_regular_file(status))
        return fail("Existing destination is not a regular file: " + relative.string());
      if (relative == "CMakeLists.txt")
        result.writes.push_back({destination, std::move(content), true});
      else if (relative == ".gitignore" || relative.generic_string().starts_with("Assets/"))
        result.preserved.push_back(relative);
      else
        return fail("Existing generated destination conflicts: " + relative.string());
    } else if (error == std::errc::no_such_file_or_directory)
      result.writes.push_back({destination, std::move(content), false});
    else
      return fail("Cannot inspect destination: " + relative.string());
    error.clear();
  }
  if (error)
    return fail("Cannot enumerate generated project");
  if (!seen.contains("CMakeLists.txt") || !seen.contains("levye.project") ||
      !seen.contains("Source/Game.cpp") || !seen.contains("Source/Main.cpp"))
    return fail("Generated project lacks required files");
  std::sort(result.writes.begin(), result.writes.end(),
            [](const auto& a, const auto& b) { return a.path < b.path; });
  std::sort(result.preserved.begin(), result.preserved.end());
  return result;
}
SemanticFreshnessSnapshot CaptureSemanticFreshness(const MigrationPlan& plan,
                                                   const fs::path& originalRoot,
                                                   const fs::path& generatedRoot) {
  SemanticFreshnessSnapshot snapshot;
  snapshot.originalRoot = originalRoot;
  snapshot.generatedRoot = generatedRoot;
  snapshot.inventory = BuildSemanticFileInventory(originalRoot, generatedRoot);
  if (!snapshot.inventory.error.empty()) {
    snapshot.error = snapshot.inventory.error;
    return snapshot;
  }
  const auto source = GenerateMigrationSource(plan);
  if (plan.projectRoot != originalRoot || !source.success || !plan.blockers.empty() ||
      plan.readiness != MigrationReadiness::IsolatedGenerationReady) {
    snapshot.error = "Semantic plan is stale or not ready";
    return snapshot;
  }
  auto capture = [&](const fs::path& path, std::vector<std::pair<fs::path, std::string>>& output) {
    std::string bytes;
    if (!Read(path, bytes))
      return false;
    output.emplace_back(path, Levye::SHA256(bytes));
    return true;
  };
  if (!capture(plan.source, snapshot.originalInputs)) {
    snapshot.error = "Original source is missing";
    return snapshot;
  }
  for (const auto& [header, hash] : plan.headerSha256)
    if (!capture(header, snapshot.originalInputs) ||
        snapshot.originalInputs.back().second != hash) {
      snapshot.error = "Required header is missing";
      return snapshot;
    }
  for (const auto& asset : plan.assets)
    if (!capture(originalRoot / plan.assetDirectory / asset.relativePath,
                 snapshot.originalInputs) ||
        snapshot.originalInputs.back().second != asset.sha256) {
      snapshot.error = "Required asset is missing";
      return snapshot;
    }
  for (const auto& write : snapshot.inventory.writes) {
    const auto relative = write.path.lexically_relative(originalRoot);
    if (!capture(generatedRoot / relative, snapshot.generatedOutputs) ||
        (write.allowReplace && !capture(write.path, snapshot.existingDestinations))) {
      snapshot.error = "Generated output or replacement is missing";
      return snapshot;
    }
  }
  for (const auto& relative : snapshot.inventory.preserved)
    if (!capture(originalRoot / relative, snapshot.existingDestinations) ||
        !capture(generatedRoot / relative, snapshot.generatedOutputs)) {
      snapshot.error = "Preserved destination is missing";
      return snapshot;
    }
  std::string game;
  if (!Read(generatedRoot / "Source/Game.cpp", game) || game != source.source) {
    snapshot.error = "Generated source differs from semantic plan";
    return snapshot;
  }
  return snapshot;
}

bool RevalidateSemanticFreshness(const MigrationPlan& plan,
                                 const SemanticFreshnessSnapshot& snapshot, std::string& error) {
  error.clear();
  if (!snapshot.error.empty()) {
    error = snapshot.error;
    return false;
  }
  const auto current =
      CaptureSemanticFreshness(plan, snapshot.originalRoot, snapshot.generatedRoot);
  if (!current.error.empty() || current.originalInputs != snapshot.originalInputs ||
      current.generatedOutputs != snapshot.generatedOutputs ||
      current.existingDestinations != snapshot.existingDestinations ||
      current.inventory.writes.size() != snapshot.inventory.writes.size() ||
      current.inventory.preserved != snapshot.inventory.preserved) {
    error =
        current.error.empty() ? "Semantic inputs, outputs or destinations changed" : current.error;
    return false;
  }
  for (std::size_t index = 0; index < current.inventory.writes.size(); ++index)
    if (current.inventory.writes[index].path != snapshot.inventory.writes[index].path ||
        current.inventory.writes[index].allowReplace !=
            snapshot.inventory.writes[index].allowReplace ||
        current.inventory.writes[index].content != snapshot.inventory.writes[index].content) {
      error = "Planned write changed";
      return false;
    }
  return true;
}
// The CLI builds only the inventory and freshness functions. External transaction
// tests compile this unit independently with the publication implementation.
#ifndef LEVYE_CLI_NO_SEMANTIC_EXECUTION
SemanticPublicationResult PublishSemanticInventory(
    const MigrationPlan& plan, const SemanticFreshnessSnapshot& snapshot,
    const Levye::TransactionFailureInjection* injection, bool rejectInstalledOutput,
    const SemanticPublicationProbe& probe) {
  SemanticPublicationResult result;
  if (!RevalidateSemanticFreshness(plan, snapshot, result.error))
    return result;
  if (!Levye::SaveConversionBackup(snapshot.originalRoot, snapshot.inventory.writes, result.backup,
                                   result.error, Levye::BackupOwner::Semantic))
    return result;
  auto verifyBackup = [&]() {
    std::string manifest, digest;
    return Read(result.backup / "manifest.txt", manifest) &&
           Read(result.backup / "manifest.sha256", digest) &&
           digest == Levye::SHA256(manifest) + "\n" &&
           manifest.starts_with("levye-convert-backup-v2\n");
  };
  if (!verifyBackup() || !RevalidateSemanticFreshness(plan, snapshot, result.error)) {
    if (result.error.empty())
      result.error = "Backup integrity check failed";
    return result;
  }
  std::string persistedManifest;
  if (!Read(result.backup / "manifest.txt", persistedManifest)) {
    result.error = "Cannot read semantic backup manifest";
    return result;
  }
  if (probe)
    probe(SemanticPublicationBoundary::BackupVerified, result.backup);
  if (!Read(result.backup / "manifest.txt", persistedManifest)) {
    result.error = "Cannot reread semantic backup manifest";
    return result;
  }
  std::ostringstream intendedManifest;
  intendedManifest << "levye-convert-backup-v2\n";
  for (const auto& write : snapshot.inventory.writes) {
    const auto relative = write.path.lexically_relative(snapshot.originalRoot);
    const auto original =
        std::find_if(snapshot.existingDestinations.begin(), snapshot.existingDestinations.end(),
                     [&](const auto& item) { return item.first == write.path; });
    if (write.allowReplace && original == snapshot.existingDestinations.end()) {
      result.error = "Replacement is missing original identity";
      return result;
    }
    intendedManifest << std::quoted(relative.generic_string()) << ' ' << write.allowReplace << ' '
                     << (write.allowReplace ? original->second : "-") << ' '
                     << Levye::SHA256(write.content) << '\n';
  }
  if (persistedManifest != intendedManifest.str()) {
    result.error = "Backup inventory differs from intended semantic publication";
    return result;
  }
  // Bind the semantic identity to the validated source bytes and complete
  // generated output inventory. The v2 manifest remains the file inventory.
  std::ostringstream identityBytes;
  identityBytes << "levye-semantic-publication-identity-v1\n" << plan.sourceSha256 << '\n';
  for (const auto& [path, hash] : snapshot.generatedOutputs)
    identityBytes << std::quoted(path.lexically_relative(snapshot.generatedRoot).generic_string())
                  << ' ' << hash << '\n';
  SemanticRecoveryIdentity identity;
  const auto ownership = Levye::ClassifyBackupOwnership(snapshot.originalRoot, result.backup);
  if (ownership.state != Levye::BackupOwnershipState::SemanticOwned) {
    result.error = "Semantic backup ownership is incomplete or invalid";
    return result;
  }
  if (!CreateSemanticRecoveryMetadata(result.backup, snapshot.originalRoot,
                                      Levye::SHA256(identityBytes.str()), identity, result.error,
                                      ownership.transaction))
    return result;
  if (ClassifySemanticRecovery(identity.root, result.backup).state !=
      SemanticRecoveryState::Prepared) {
    result.error = "Semantic backup evidence is not prepared";
    return result;
  }
  if (probe)
    probe(SemanticPublicationBoundary::MetadataVerified, result.backup);
  if (!RevalidateSemanticFreshness(plan, snapshot, result.error))
    return result;
  if (!WriteSemanticPublicationMarker(result.backup, identity, false, result.error))
    return result;
  if (probe)
    probe(SemanticPublicationBoundary::StartVerified, result.backup);
  bool started = false, completed = false;
  if (!ReadSemanticPublicationMarkers(result.backup, identity, started, completed, result.error) ||
      !started || completed) {
    if (result.error.empty())
      result.error = "Publication start evidence is invalid";
    return result;
  }
  if (!Levye::CommitFiles(snapshot.originalRoot, snapshot.inventory.writes, result.error, injection,
                          [&](std::string& validationError) {
                            if (rejectInstalledOutput) {
                              validationError = "Injected installed-output validation failure";
                              return false;
                            }
                            for (const auto& write : snapshot.inventory.writes) {
                              std::string actual;
                              if (!Read(write.path, actual) || actual != write.content) {
                                validationError =
                                    "Installed semantic output differs from inventory";
                                return false;
                              }
                            }
                            return true;
                          }))
    return result;
  if (probe)
    probe(SemanticPublicationBoundary::InstallVerified, result.backup);
  if (!WriteSemanticPublicationMarker(result.backup, identity, true, result.error, [&] {
        if (probe)
          probe(SemanticPublicationBoundary::CompletionCreated, result.backup);
      }))
    return result;
  if (ClassifySemanticRecovery(identity.root, result.backup).state !=
      SemanticRecoveryState::Completed) {
    result.error = "Completed semantic publication evidence is inconsistent";
    return result;
  }
  result.success = true;
  return result;
}
#endif
}  // namespace LevyeCLI
