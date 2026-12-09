#include "CleanCommand.hpp"

#include <Levye/Project/ProjectLoader.hpp>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#ifdef _WIN32

bool PrepareWindowsRemoval(const std::filesystem::path& path) {
  namespace fs = std::filesystem;

  const DWORD attributes = GetFileAttributesW(path.c_str());

  if (attributes == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = GetLastError();

    return error == ERROR_FILE_NOT_FOUND ||
           error == ERROR_PATH_NOT_FOUND;
  }

  // Never traverse or modify reparse points, including junctions.
  if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
    return true;

  if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
    std::error_code error;
    fs::directory_iterator iterator(path, error);
    const fs::directory_iterator end;

    while (!error && iterator != end) {
      if (!PrepareWindowsRemoval(iterator->path()))
        return false;

      iterator.increment(error);
    }

    if (error)
      return false;
  }

  if (attributes & FILE_ATTRIBUTE_READONLY) {
    DWORD updated = attributes & ~FILE_ATTRIBUTE_READONLY;

    if (updated == 0)
      updated = FILE_ATTRIBUTE_NORMAL;

    if (!SetFileAttributesW(path.c_str(), updated))
      return false;
  }

  return true;
}

#endif

bool RemoveDirectory(const std::filesystem::path& path) {
#ifdef _WIN32
  if (!PrepareWindowsRemoval(path)) {
    std::cerr << "[Levye] Failed to prepare "
              << path << " for removal.\n";

    return false;
  }
#endif

  std::error_code error;

  std::filesystem::remove_all(path, error);

  if (error) {
    std::cerr << "[Levye] Failed to remove "
              << path << ": " << error.message() << '\n';

    return false;
  }

  return true;
}

bool RemoveWebDirectories(const std::filesystem::path& root,
                          const std::string& suffix) {
  namespace fs = std::filesystem;

  std::error_code error;

  if (!fs::exists(root, error) && !error)
    return true;

  fs::directory_iterator iterator(root, error);
  const fs::directory_iterator end;

  bool success = true;

  while (!error && iterator != end) {
    const auto path = iterator->path();
    const auto name = path.filename().string();

    iterator.increment(error);

    if (name == suffix || name.starts_with(suffix + "-")) {
      if (!RemoveDirectory(path))
        success = false;
    }
  }

  if (error) {
    std::cerr << "[Levye] Failed to enumerate " << root
              << ": " << error.message() << '\n';
    return false;
  }

  return success;
}

}  // namespace

namespace Levye {

bool CleanCommand::Execute(const std::filesystem::path& projectDirectory,
                           BuildConfiguration configuration, ProjectPlatform platform) {
  const std::string configurationName{ToString(configuration)};
  const auto project = ProjectLoader::Load(projectDirectory / "levye.project");
  if (!project)
    return false;
  platform = ResolveProjectPlatform(platform, project->defaultPlatform);

  if (platform == ProjectPlatform::Web) {
  const std::string suffix = "Web" + configurationName;

  const bool buildRemoved =
      RemoveWebDirectories(projectDirectory / "Build", suffix);

  const bool targetsRemoved =
      RemoveWebDirectories(projectDirectory / "Targets", suffix);

  if (!buildRemoved || !targetsRemoved)
    return false;

  std::cout << "[Levye] Cleaned Web "
            << configurationName << " build.\n";

  return true;
}

  const std::string prefix = platform == ProjectPlatform::Android ? "android-"
                             : platform == ProjectPlatform::IOS   ? "ios-"
                                                                  : "";

  const std::filesystem::path buildDirectory =
      projectDirectory / "Build" / (prefix + configurationName);

  const std::filesystem::path targetDirectory =
      projectDirectory / "Targets" / (prefix + configurationName);

  /*
   * Build and Targets are intentionally cleaned separately. Build contains
   * CMake-generated files while Targets contains the runnable game and
   * reloadable game module.
   */
  const bool buildRemoved = RemoveDirectory(buildDirectory);

  const bool targetsRemoved = RemoveDirectory(targetDirectory);

  if (!buildRemoved || !targetsRemoved)
    return false;

  std::cout << "[Levye] Cleaned " << configurationName << " build.\n";

  return true;
}

bool CleanCommand::ExecuteAll(const std::filesystem::path& projectDirectory) {
  const std::filesystem::path buildDirectory = projectDirectory / "Build";

  const std::filesystem::path targetDirectory = projectDirectory / "Targets";

  const bool buildRemoved = RemoveDirectory(buildDirectory);

  const bool targetsRemoved = RemoveDirectory(targetDirectory);

  if (!buildRemoved || !targetsRemoved)
    return false;

  std::cout << "[Levye] Cleaned all builds.\n";

  return true;
}

}  // namespace Levye
