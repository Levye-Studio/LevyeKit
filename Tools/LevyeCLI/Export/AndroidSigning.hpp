#pragma once

#include <filesystem>
#include <string_view>

namespace Levye {

/** @brief Prepares project configuration for Android production signing. */
class AndroidSigning {
 public:
  /** @brief Ensures the project has a usable production-signing configuration. */
  static bool EnsureConfigured(const std::filesystem::path& projectDirectory,
                               std::string_view format);
};

}  // namespace Levye
