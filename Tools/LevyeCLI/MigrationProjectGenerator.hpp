#pragma once

#include "MigrationPlan.hpp"
#include "MigrationSourceGenerator.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief Result of an isolated, template-based standalone project generation.
 * @note On success, files are relative to the published project root. On failure,
 * error explains why no destination was published.
 */
struct MigrationProjectResult {
  bool success = false;
  std::string error;
  std::vector<std::filesystem::path> files;
  std::vector<std::string> warnings;
};

/** @brief Packages a validated native plan and source using the current project template.
 * @param plan Native semantic migration plan; JSON is not accepted as authority.
 * @param source Validated generated Game API v17 source.
 * @param destination New external project directory; it must not already exist.
 * @param templateDirectory Current LevyeKit default project template.
 * @param frameworkRoot Current LevyeKit checkout for normal template dependency resolution.
 * @return Complete structural result or failure without a published partial destination.
 * @note The destination must be absent. The function copies verified project-owned
 * dependencies into a private staging directory and publishes them by rename.
 * It does not configure CMake, compile, link or execute the project.
 * @warning A successful structural result does not establish gameplay or platform
 * compatibility; unresolved original link requirements remain in warnings.
 */
[[nodiscard]] MigrationProjectResult GenerateMigrationProject(
    const MigrationPlan& plan, const MigrationSourceResult& source,
    const std::filesystem::path& destination, const std::filesystem::path& templateDirectory,
    const std::filesystem::path& frameworkRoot);

}  // namespace LevyeCLI
