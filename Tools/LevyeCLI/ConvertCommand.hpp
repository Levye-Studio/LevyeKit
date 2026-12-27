
#pragma once

#include <filesystem>

namespace Levye {

/** @brief Converts a supported CMake C++ project into a LevyeKit project. */
class ConvertCommand {
 public:
  /** @brief Plans or applies a project conversion.
   * @param projectDirectory Existing standalone project directory.
   * @param frameworkRoot LevyeKit installation containing the default template.
   * @param dryRun Print the plan without writing files.
   * @param check Report whether conversion is pending without writing files.
   * @param assetOverride Optional project-relative asset directory.
   * @param cmakeBuildDirectory Existing File API build directory, valid only with check.
   * @return 0 for success/current, 2 for a pending check, or 1 on error.
   * @note An applied conversion creates a recoverable backup; it does not build the project.
   */
  static int Execute(const std::filesystem::path& projectDirectory,
                     const std::filesystem::path& frameworkRoot, bool dryRun, bool check,
                     const std::filesystem::path& assetOverride = {},
                     const std::filesystem::path& cmakeBuildDirectory = {});

  /** @brief Restores a converted project when its generated files are unchanged.
   * @param projectDirectory Project containing a conversion backup.
   * @return 0 on successful or already completed rollback, 1 on error or conflict.
   */
  static int Rollback(const std::filesystem::path& projectDirectory);
};

}  // namespace Levye
