#pragma once

#include <Levye/Platform/ExecutablePath.hpp>
#include <string>
#include <string_view>

#include "ProcessArguments.hpp"

namespace LevyeCLI {

inline std::string AndroidToolchainCommand(std::string_view mode) {
  const auto framework = Levye::ExecutablePath::GetDirectory()
                             .parent_path().parent_path().parent_path();
  const auto script = framework / "Platforms/Android/with-android.sh";
  return "bash " + QuoteArgument(script.string()) + " " + QuoteArgument(std::string(mode)) + " ";
}

}  // namespace LevyeCLI
