#pragma once

#include <Levye/Platform/ExecutablePath.hpp>
#include <string>
#include <string_view>

#include "BashProcess.hpp"

namespace LevyeCLI {

/** @brief Builds arguments for the Android provisioning wrapper passed to RunBash. */
inline std::string AndroidToolchainArguments(std::string_view mode) {
  const auto framework = Levye::ExecutablePath::GetDirectory()
                             .parent_path().parent_path().parent_path();
  const auto script = framework / "Platforms/Android/with-android.sh";
  return QuoteArgument(BashPath(script)) + " " + QuoteArgument(std::string(mode)) + " ";
}

}  // namespace LevyeCLI
