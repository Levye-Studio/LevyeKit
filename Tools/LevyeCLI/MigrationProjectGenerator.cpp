#include "MigrationProjectGenerator.hpp"

#include "ProjectGenerator.hpp"
#include <Levye/Project/ProjectLoader.hpp>

#include "SHA256.hpp"

#include <algorithm>
#include <fstream>
#include <random>
#include <set>

namespace LevyeCLI {
namespace {

/** @brief Reads only bounded dependency and generated-template bytes. */
std::string Read(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream || stream.tellg() < 0 || stream.tellg() > 2 * 1024 * 1024)
    return {};
  stream.seekg(0);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/** @brief Updates one known numeric field in a freshly copied template. */
bool SetNumber(std::string& content, std::string_view key, int value) {
  const std::string prefix = std::string(key) + " = ";
  const auto pos = content.find(prefix);
  if (pos == std::string::npos || content.find(prefix, pos + prefix.size()) != std::string::npos)
    return false;
  const auto start = pos + prefix.size();
  const auto end = content.find_first_not_of("0123456789", start);
  if (end == start)
    return false;
  content.replace(start, end - start, std::to_string(value));
  return true;
}

/** @brief Writes a file owned by the current staging directory. */
bool Write(const std::filesystem::path& path, std::string_view bytes) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(output);
}

/** @brief Checks path containment without relying on textual `..` normalization. */
bool Contained(const std::filesystem::path& root, const std::filesystem::path& path) {
  std::error_code error;
  const auto base = std::filesystem::weakly_canonical(root, error);
  const auto full = std::filesystem::weakly_canonical(path, error);
  return !error && full.native().rfind(base.native() + "/", 0) == 0 &&
         !std::filesystem::is_symlink(path);
}

}  // namespace

MigrationProjectResult GenerateMigrationProject(const MigrationPlan& plan,
                                                const MigrationSourceResult& source,
                                                const std::filesystem::path& destination,
                                                const std::filesystem::path& templateDirectory,
                                                const std::filesystem::path& frameworkRoot) {
  MigrationProjectResult result;
  auto fail = [&](std::string reason) {
    result.error = std::move(reason);
    return result;
  };
  if (!destination.is_absolute() || destination.empty() ||
      !std::filesystem::is_directory(destination.parent_path()) ||
      std::filesystem::exists(destination) ||
      std::filesystem::is_symlink(destination.parent_path()))
    return fail("Destination must be a new directory under an existing parent");
  const auto validated = GenerateMigrationSource(plan);
  if (!validated.success || !source.success || source.source != validated.source ||
      source.dependencies != validated.dependencies)
    return fail("Native source or dependency evidence is stale or inconsistent");
  if (plan.windowWidth <= 0 || plan.windowHeight <= 0 || plan.targetFps <= 0 ||
      plan.windowTitle.empty() || plan.targetName.empty() ||
      Levye::ProjectGenerator::CreateTargetName(plan.targetName) != plan.targetName ||
      plan.sourceExclusions.size() != 1 || plan.sourceExclusions.front() != plan.source)
    return fail("Project identity, display or source exclusion is unverified");
  if (!std::filesystem::is_directory(templateDirectory) ||
      !std::filesystem::is_regular_file(frameworkRoot / "CMakeLists.txt"))
    return fail("Framework template or root is missing");

  std::vector<std::pair<std::filesystem::path, std::string>> owned;
  std::set<std::filesystem::path> targetPaths;
  std::set<std::filesystem::path> includeDirectories;
  for (const auto& [header, fingerprint] : plan.headerSha256) {
    const auto bytes = Read(header);
    if (bytes.empty() || Levye::SHA256(bytes) != fingerprint || std::filesystem::is_symlink(header))
      return fail("Required dependency changed or is unsafe: " + header.string());
    if (Contained(plan.projectRoot, header)) {
      std::error_code error;
      const auto relative = std::filesystem::relative(header, plan.projectRoot, error);
      if (error || relative.empty() || relative.is_absolute() ||
          relative.string().find("..") != std::string::npos)
        return fail("Project dependency path escapes its root");
      const auto target = std::filesystem::path("Source") / relative;
      if (!targetPaths.insert(target).second)
        return fail("Conflicting destination dependency path");
      owned.emplace_back(target, bytes);
      includeDirectories.insert(target.parent_path());
    } else {
      // The current semantic backend uses framework-managed cached raylib headers.
      if (header.generic_string().find("/dependencies/raylib/" + plan.inspectedRaylibVersion +
                                       "/source/src/") == std::string::npos)
        return fail("Unverified external header dependency: " + header.string());
    }
  }
  if (owned.empty())
    return fail("Project-owned header dependency evidence is missing");
  if (plan.assetDirectory.empty() || plan.assetDirectory.is_absolute() ||
      plan.assetDirectory.string().find("..") != std::string::npos ||
      plan.assetDirectory.string().find('"') != std::string::npos ||
      plan.assetDirectory.string().find('\\') != std::string::npos)
    return fail("Selected asset directory cannot be represented safely");
  std::vector<std::pair<std::filesystem::path, std::string>> assets;
  for (const auto& asset : plan.assets) {
    const auto original = plan.projectRoot / plan.assetDirectory / asset.relativePath;
    const auto content = Read(original);
    if (asset.relativePath.empty() || asset.relativePath.is_absolute() ||
        asset.relativePath.string().find("..") != std::string::npos ||
        !Contained(plan.projectRoot / plan.assetDirectory, original) || content.empty() ||
        Levye::SHA256(content) != asset.sha256)
      return fail("Asset fingerprint or path is unsafe: " + asset.relativePath.string());
    assets.emplace_back(plan.assetDirectory / asset.relativePath, content);
  }
  for (const auto& fact : plan.discoveryEvidence) {
    if (!fact.starts_with("link: "))
      continue;
    const auto separator = fact.rfind(" links ");
    if (separator == std::string::npos)
      return fail("Unresolved link dependency evidence");
    const auto library = fact.substr(separator + 7);
    if (library == "raylib")
      continue;
    if (library == "winmm") {
      result.warnings.push_back(
          "Original Windows winmm linkage is not validated or registered "
          "for the desktop-only generated project");
      continue;
    }
    return fail("Unsupported original link dependency: " + library);
  }

  std::random_device random;
  std::filesystem::path staging;
  std::error_code error;
  for (int attempt = 0; attempt < 16; ++attempt) {
    staging = destination.parent_path() /
              (".levye-migration-" + std::to_string(random()) + "-" + std::to_string(random()));
    if (std::filesystem::create_directory(staging, error))
      break;
  }
  if (!std::filesystem::is_directory(staging))
    return fail("Cannot create exclusive staging directory");
  auto cleanup = [&]() {
    std::error_code ignored;
    std::filesystem::remove_all(staging, ignored);
  };
  if (!Levye::ProjectGenerator::Generate(plan.windowTitle, staging, templateDirectory,
                                         frameworkRoot, {}, false, false, false, plan.targetName)) {
    cleanup();
    return fail("Default project template generation failed");
  }
  const auto project = staging / plan.targetName;
  const auto gamePath = project / "Source/Game.cpp";
  if (!Write(gamePath, source.source)) {
    cleanup();
    return fail("Cannot write generated game source");
  }
  for (const auto& [relative, bytes] : owned) {
    const auto target = project / relative;
    std::filesystem::create_directories(target.parent_path(), error);
    if (error || std::filesystem::exists(target) || !Write(target, bytes) ||
        Levye::SHA256(Read(target)) != Levye::SHA256(bytes)) {
      cleanup();
      return fail("Dependency copy failed integrity or collision check");
    }
  }
  for (const auto& [relative, bytes] : assets) {
    const auto target = project / relative;
    std::filesystem::create_directories(target.parent_path(), error);
    if (error || std::filesystem::exists(target) || !Write(target, bytes) ||
        Levye::SHA256(Read(target)) != Levye::SHA256(bytes)) {
      cleanup();
      return fail("Asset copy failed integrity or collision check");
    }
  }
  const auto manifestPath = project / "levye.project";
  auto manifest = Read(manifestPath);
  if (plan.assetDirectory != "Assets") {
    const auto marker = std::string("assets = \"Assets\"");
    const auto position = manifest.find(marker);
    if (position == std::string::npos) {
      cleanup();
      return fail("Template asset path is missing");
    }
    manifest.replace(position, marker.size(),
                     "assets = \"" + plan.assetDirectory.generic_string() + "\"");
  }
  if (manifest.empty() || !SetNumber(manifest, "logical_width", plan.windowWidth) ||
      !SetNumber(manifest, "logical_height", plan.windowHeight) ||
      !SetNumber(manifest, "target_fps", plan.targetFps) ||
      !SetNumber(manifest, "window_width", plan.windowWidth) ||
      !SetNumber(manifest, "window_height", plan.windowHeight) || !Write(manifestPath, manifest)) {
    cleanup();
    return fail("Canonical display fields are missing from the project template");
  }
  const auto config = Levye::ProjectLoader::Load(manifestPath);
  if (!config || config->name != plan.windowTitle || config->target != plan.targetName ||
      config->defaultPlatform != "desktop" || config->display.logical.width != plan.windowWidth ||
      config->display.logical.height != plan.windowHeight || config->targetFPS != plan.targetFps ||
      config->assetDirectory != plan.assetDirectory.generic_string()) {
    cleanup();
    return fail("Generated manifest did not round-trip through ProjectLoader");
  }
  const auto cmakePath = project / "CMakeLists.txt";
  auto cmake = Read(cmakePath);
  if (cmake.empty() || cmake.find("add_library(\n    Game") == std::string::npos ||
      cmake.find("add_executable(\n    " + plan.targetName) == std::string::npos ||
      cmake.find("FetchContent_Declare(raylib") != std::string::npos) {
    cleanup();
    return fail("Default CMake target structure is incompatible");
  }
  cmake += "\n# Verified original header locations for the migrated Game module.\n";
  for (const auto& directory : includeDirectories)
    cmake += "target_include_directories(Game PRIVATE \"${CMAKE_CURRENT_SOURCE_DIR}/" +
             directory.generic_string() + "\")\n";
  if (!Write(cmakePath, cmake)) {
    cleanup();
    return fail("Cannot register verified project header directories");
  }
  for (const auto& entry : std::filesystem::recursive_directory_iterator(project))
    if (entry.is_regular_file())
      result.files.push_back(std::filesystem::relative(entry.path(), project));
  std::sort(result.files.begin(), result.files.end());
  result.warnings.insert(result.warnings.end(), plan.warnings.begin(), plan.warnings.end());
  result.warnings.push_back(
      "Original platform-specific CMake requirements require later review; "
      "Windows linkage is not validated by desktop structural checks");
  std::filesystem::rename(project, destination, error);
  if (error) {
    cleanup();
    return fail("Cannot publish complete staged project: " + error.message());
  }
  cleanup();
  result.success = true;
  return result;
}

}  // namespace LevyeCLI
