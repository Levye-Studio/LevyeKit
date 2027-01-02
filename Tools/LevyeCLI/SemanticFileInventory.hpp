#pragma once
#include "FileTransaction.hpp"
#include "MigrationPlan.hpp"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
namespace LevyeCLI {
/** @brief Read-only mapping of generated files to per-file writes. */
struct SemanticFileInventory {
  std::vector<Levye::PendingFile> writes;
  std::vector<std::filesystem::path> preserved;
  std::string error;
};
/** @brief Lists deterministic writes without changing either project.
 * @param originalRoot Existing original project directory.
 * @param generatedRoot Validated isolated project directory.
 * @return Ordered writes or a blocking diagnostic; errors leave writes empty.
 * @note Only root CMakeLists.txt may replace an existing file. Backup and
 * publication are separate operations.
 */
[[nodiscard]] SemanticFileInventory BuildSemanticFileInventory(
    const std::filesystem::path& originalRoot, const std::filesystem::path& generatedRoot);
/** @brief Fingerprints of validated inputs and destination state for repeated preflight. */
struct SemanticFreshnessSnapshot {
  SemanticFileInventory inventory;
  std::filesystem::path originalRoot;
  std::filesystem::path generatedRoot;
  std::vector<std::pair<std::filesystem::path, std::string>> originalInputs;
  std::vector<std::pair<std::filesystem::path, std::string>> generatedOutputs;
  std::vector<std::pair<std::filesystem::path, std::string>> existingDestinations;
  std::string error;
};
/** @brief Captures semantic, generated-output and destination evidence without writing. */
[[nodiscard]] SemanticFreshnessSnapshot CaptureSemanticFreshness(
    const MigrationPlan& plan, const std::filesystem::path& originalRoot,
    const std::filesystem::path& generatedRoot);
/** @brief Rechecks a snapshot immediately before a later backup or publication. */
[[nodiscard]] bool RevalidateSemanticFreshness(const MigrationPlan& plan,
                                               const SemanticFreshnessSnapshot& snapshot,
                                               std::string& error);
/** @brief Result of disposable semantic publication using existing v2 backup and transaction. */
struct SemanticPublicationResult {
  bool success = false;
  std::filesystem::path backup;
  std::string error;
};
/** @brief Internal test boundaries for disposable publication fixtures. */
enum class SemanticPublicationBoundary {
  BackupVerified,
  MetadataVerified,
  StartVerified,
  InstallVerified,
  CompletionCreated
};
using SemanticPublicationProbe =
    std::function<void(SemanticPublicationBoundary, const std::filesystem::path&)>;
/** @brief Revalidates and publishes a previously captured inventory in a disposable root.
 * @note This internal entry point does not activate the production converter CLI.
 */
[[nodiscard]] SemanticPublicationResult PublishSemanticInventory(
    const MigrationPlan& plan, const SemanticFreshnessSnapshot& snapshot,
    const Levye::TransactionFailureInjection* injection = nullptr,
    bool rejectInstalledOutput = false, const SemanticPublicationProbe& probe = {});
}  // namespace LevyeCLI
