
#pragma once

#include "CMakeFileAPI.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace Levye {

/** @brief CMake target kind recognized by the project converter. */
enum class ConversionProjectType { Executable, StaticLibrary, SharedLibrary, Unsupported };

/** @brief Detected application entry-point and lifecycle shape. */
enum class ConversionLifecycle {
  NoEntryPoint,
  StandardMain,
  RaylibApplication,
  SDLApplication,
  GLFWApplication,
  Unknown
};

/** @brief A read-only capability or migration blocker found in the source tree.
 * @note Findings inform the adapter workflow; conversion eligibility is determined by errors.
 */
struct ConversionFinding {
  std::string category;
  std::string detail;
  bool requiresAdapter = false;
};

/** @brief Source and build properties collected for one candidate CMake target.
 * @note Only literal C++ sources and a restricted set of target settings are analyzed.
 */
struct ConversionTarget {
  std::string name;
  ConversionProjectType type = ConversionProjectType::Unsupported;

  std::vector<std::filesystem::path> sources;
  std::vector<std::string> dependencies;
  std::vector<std::string> includeDirectories;
  std::vector<std::string> compileDefinitions;
  std::vector<std::string> compileOptions;
  std::vector<std::string> cmakeSettings;
};

/** @brief Read-only analysis used to plan project conversion.
 * Paths are project-relative except projectRoot; errors prevent automatic conversion.
 */
struct ConversionAnalysis {
  std::filesystem::path projectRoot;
  std::vector<ConversionTarget> targets;
  std::vector<std::string> warnings;
  std::vector<std::string> errors;
  std::vector<ConversionFinding> findings;
  std::vector<DiscoveryFact> discoveryFacts;
  std::vector<std::filesystem::path> observedSources;
  std::vector<std::string> observedTargets;
  std::vector<std::string> observedDependencies;

  ConversionLifecycle lifecycle = ConversionLifecycle::Unknown;

  std::filesystem::path entryPoint;
  std::filesystem::path assetDirectory = "Assets";
  std::string projectName;
  std::string originalCMake;
  std::string requestedRaylibVersion;
  std::string drawCalls;
  int cppStandard = 0;
  int windowWidth = 0;
  int windowHeight = 0;
  int targetFPS = 0;
  bool alreadyLevyeKit = false;

  /** @brief Reports whether analysis found conversion-blocking errors.
   * @return True when the error list is empty; warnings and findings do not block conversion.
   */
  bool CanConvert() const {
    return errors.empty();
  }
};

#ifdef LEVYE_WITH_EXPERIMENTAL_CONVERTER
struct PreviewTarget {
  std::string project, name;
  std::filesystem::path source;
  std::vector<std::filesystem::path> headers;
  std::string rootDigest, targetDigest;
  bool operator==(const PreviewTarget&) const = default;
};

bool DiscoverPreviewTarget(const ConversionAnalysis& analysis, PreviewTarget& target,
                           std::string& error);

void InspectPreviewSources(ConversionAnalysis& result, const std::filesystem::path& source);
#endif
void InspectConversionAssets(ConversionAnalysis& result,
                             const std::filesystem::path& assetOverride);

/** @brief Inspects a CMake project without changing its files. */
class ProjectAnalyzer {
 public:
  /** @brief Analyzes a project root for supported conversion patterns without writing files.
   * @param projectRoot Existing, nonsymlink project directory.
   * @param assetOverride Optional existing project-relative asset directory; bypasses discovery.
   * @return Detected properties, warnings, findings, and conversion-blocking errors.
   */
  static ConversionAnalysis Analyze(const std::filesystem::path& projectRoot,
                                    const std::filesystem::path& assetOverride = {});
};

}  // namespace Levye
