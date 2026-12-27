#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "FileTransaction.hpp"

namespace Levye {

/** @brief Persists pre-conversion files and SHA-256 fingerprints of planned outputs.
 * @param root Project directory containing the conversion outputs.
 * @param files Planned writes whose prior contents and output hashes are recorded.
 * @param backup Receives the newly created backup directory, including on later write failure.
 * @param error Receives a failure diagnostic.
 * @return True when the backup manifest and original files were written.
 * @note A failed write can leave an incomplete backup for the caller to clean up.
 */
bool SaveConversionBackup(const std::filesystem::path& root, const std::vector<PendingFile>& files,
                          std::filesystem::path& backup, std::string& error);

/** @brief Restores the latest valid active conversion backup without overwriting edited files.
 * @param root Project directory containing conversion backups.
 * @param error Receives a failure or conflict diagnostic.
 * @return True on restoration or when a completed rollback still matches the project.
 * @note An interrupted rollback may be resumed using its recorded start marker.
 */
bool RollbackConversion(const std::filesystem::path& root, std::string& error);

}  // namespace Levye
