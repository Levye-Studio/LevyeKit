#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "FileTransaction.hpp"

namespace Levye {

/** @brief Explicit owner of a newly created v2 conversion backup. */
enum class BackupOwner { Strict, Semantic };
/** @brief Read-only ownership outcome for an explicitly selected backup. */
enum class BackupOwnershipState {
  StrictOwned,
  SemanticOwned,
  LegacyUnmarked,
  Incomplete,
  Invalid,
  Ambiguous
};
/** @brief Verified ownership identity; empty fields are not authorization. */
struct BackupOwnershipResult {
  BackupOwnershipState state = BackupOwnershipState::Invalid;
  std::string transaction;
  std::string manifestSha256;
  std::string reason;
};

/** @brief Classifies an explicit direct backup without modifying filesystem evidence. */
[[nodiscard]] BackupOwnershipResult ClassifyBackupOwnership(
    const std::filesystem::path& trustedRoot, const std::filesystem::path& backup);

/** @brief Uses strict rollback's conservative candidate ordering to identify the selected route. */
[[nodiscard]] bool SelectRollbackRoute(const std::filesystem::path& root,
                                       std::filesystem::path& selectedBackup,
                                       BackupOwnershipState& owner, std::string& error);

/** @brief Persists pre-conversion files and SHA-256 fingerprints of planned outputs.
 * @param root Project directory containing the conversion outputs.
 * @param files Planned writes whose prior contents and output hashes are recorded.
 * @param backup Receives the newly created backup directory, including on later write failure.
 * @param error Receives a failure diagnostic.
 * @param owner Explicit converter owner; the default retains strict caller compatibility.
 * @return True when original bytes, v2 evidence, and the owner claim are verified.
 * @note A failed write can leave an incomplete backup for the caller to clean up.
 */
bool SaveConversionBackup(const std::filesystem::path& root, const std::vector<PendingFile>& files,
                          std::filesystem::path& backup, std::string& error,
                          BackupOwner owner = BackupOwner::Strict);

/** @brief Restores the latest valid active conversion backup without overwriting edited files.
 * @param root Project directory containing conversion backups.
 * @param error Receives a failure or conflict diagnostic.
 * @return True on restoration or when a completed rollback still matches the project.
 * @note An interrupted rollback may be resumed using its recorded start marker.
 */
bool RollbackConversion(const std::filesystem::path& root, std::string& error);

}  // namespace Levye
