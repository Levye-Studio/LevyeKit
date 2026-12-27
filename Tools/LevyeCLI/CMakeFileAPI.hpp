#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Levye {

/** @brief Origin and certainty of a converter discovery fact. */
enum class DiscoveryState { StaticCandidate, ConfiguredFact, Unknown, Conflict };

/** @brief A normalized observation shared by static and configured discovery. */
struct DiscoveryFact {
  std::string category;
  std::string subject;
  std::string value;
  DiscoveryState state = DiscoveryState::Unknown;
};

/** @brief A source listed by a configured CMake target. */
struct ConfiguredSource {
  std::string path;
  std::string ownership;
  bool generated = false;
  int compileGroup = -1;
};

/** @brief Effective settings for one CMake language compile group. */
struct ConfiguredCompileGroup {
  std::string language;
  std::string standard;
  std::vector<std::string> includes;
  std::vector<std::string> definitions;
  std::vector<std::string> options;
};

/** @brief One configured CMake target and its relationships. */
struct ConfiguredTarget {
  std::string configuration;
  std::string name;
  std::string id;
  std::string type;
  std::string project;
  std::string sourceDirectory;
  std::string binaryDirectory;
  std::vector<std::string> dependencies;
  std::vector<ConfiguredSource> sources;
  std::vector<ConfiguredCompileGroup> compileGroups;
  std::vector<std::string> linkFragments;
};

/** @brief Configured project name and its codemodel directory memberships. */
struct ConfiguredProject {
  std::string name;
  std::vector<std::string> sourceDirectories;
  std::vector<std::string> binaryDirectories;
};

/** @brief Validated codemodel data from an existing CMake File API reply.
 * @note Matching paths do not establish freshness or trust in the configured scripts.
 */
struct ConfiguredDiscovery {
  std::string sourceDirectory;
  std::string binaryDirectory;
  std::vector<std::string> configurations;
  std::vector<std::string> projects;
  std::vector<ConfiguredProject> projectDetails;
  std::vector<ConfiguredTarget> targets;
  std::vector<DiscoveryFact> facts;
  std::vector<std::string> warnings;
  std::string error;
};

/** @brief Reads existing File API codemodel-v2 replies without running CMake.
 * @param projectRoot Expected source directory.
 * @param buildDirectory Existing configured binary directory; never modified.
 * @return Validated data or an actionable error. Replies remain untrusted observations.
 */
ConfiguredDiscovery ReadCMakeFileAPI(const std::filesystem::path& projectRoot,
                                     const std::filesystem::path& buildDirectory);

}  // namespace Levye
