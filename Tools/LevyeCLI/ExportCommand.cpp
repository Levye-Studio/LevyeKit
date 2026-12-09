#include "ExportCommand.hpp"

#include <Levye/Project/ProjectLoader.hpp>
#include <iostream>

#include "Export/AndroidExporter.hpp"
#include "Export/DesktopExporter.hpp"
#include "Export/WebExporter.hpp"

#if defined(__APPLE__)
#include "Export/IOSExporter.hpp"
#endif

namespace Levye {

bool ExportCommand::Execute(
    const std::filesystem::path& projectDirectory,
    const ExportOptions& options) {

  const auto project =
      ProjectLoader::Load(projectDirectory / "levye.project");

  if (!project)
    return false;

  const auto platform =
      ResolveProjectPlatform(options.platform, project->defaultPlatform);

  if (options.format == "zip" && platform != ProjectPlatform::Web) {
    std::cerr << "[Levye] --zip requires HTML export.\n";
    return false;
  }

  switch (platform) {
    case ProjectPlatform::Android:
      return AndroidExporter::Execute(
          projectDirectory, options.format);

    case ProjectPlatform::Desktop:
      return DesktopExporter::Execute(
          projectDirectory, options.format);

    case ProjectPlatform::Web:
      return WebExporter::Execute(
          projectDirectory, options.format);

    case ProjectPlatform::IOS:
#if defined(__APPLE__)
      return IOSExporter::Execute(
          projectDirectory, options.format);
#else
      std::cerr << "[Levye] iOS export requires macOS and Xcode.\n";
      return false;
#endif

    default:
      std::cerr << "[Levye] Export is unavailable for "
                   "the selected platform.\n";

      return false;
  }
}

}  // namespace Levye