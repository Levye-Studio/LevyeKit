#pragma once

#include "MigrationPlan.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief Validated, in-memory source and dependency inventory for isolated generation. */
struct MigrationSourceResult {
  bool success = false;
  std::string source;
  std::string error;
  std::vector<std::filesystem::path> dependencies;
};

/** @brief Generates Game API v17 source from a native, evidence-backed plan.
 * @param plan Native plan from the semantic planner, never untrusted JSON.
 * @return Complete source or an error; no files are written on failure.
 * @note Supports verified plain-value state and direct ordered frame statements only.
 */
[[nodiscard]] MigrationSourceResult GenerateMigrationSource(const MigrationPlan& plan);

/** @brief Writes a successful result to a new file without replacing an existing file.
 * @param result Successful in-memory source.
 * @param destination New output file under an existing directory.
 * @param error Receives a collision or write failure diagnostic.
 * @return True only when the complete file was written.
 */
[[nodiscard]] bool WriteGeneratedMigrationSource(const MigrationSourceResult& result,
                                                 const std::filesystem::path& destination,
                                                 std::string& error);

}  // namespace LevyeCLI
