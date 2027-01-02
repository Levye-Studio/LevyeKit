#include "ConvertCommand.hpp"

#include "CMakeFileAPI.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <vector>

#include "FileTransaction.hpp"
#include "ConversionBackup.hpp"
#include "ProjectAnalyzer.hpp"
#ifdef LEVYE_WITH_EXPERIMENTAL_CONVERTER
#include "MigrationPlanner.hpp"
#include "MigrationProjectGenerator.hpp"
#include "SemanticFileInventory.hpp"
#include "SHA256.hpp"
#include <cstdlib>
#include <random>
#include <regex>
#include <map>
#endif
#include "ProjectCMakeMigration.hpp"
#include "ProjectGenerator.hpp"
#include "ProjectIDE.hpp"
#include "ProjectModuleMigration.hpp"
#ifndef LEVYE_CLI_NO_SEMANTIC_EXECUTION
#include "SemanticRecoveryClassifier.hpp"
#include "SemanticRecoveryLifecycle.hpp"
#include "SemanticRollbackLifecycle.hpp"
#endif


namespace Levye {
namespace {
namespace fs = std::filesystem;

/** @brief Proposed writes, preserved paths, and diagnostics before any mutation. */
struct ConversionPlan {
  std::vector<PendingFile> files;
  std::vector<fs::path> preserved;
  std::vector<std::string> notes;
  std::string error;
};

bool ReadRegular(const fs::path& path, std::string& text) {
  std::error_code ec;
  if (!fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
    return false;
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return false;
  text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return !input.bad();
}

bool ReplaceOnce(std::string& text, std::string_view oldValue, std::string_view newValue) {
  const auto at = text.find(oldValue);
  if (at == std::string::npos || text.find(oldValue, at + oldValue.size()) != std::string::npos)
    return false;
  text.replace(at, oldValue.size(), newValue);
  return true;
}

bool SafeMissing(const fs::path& path) {
  std::error_code ec;
  const auto status = fs::symlink_status(path, ec);
  return ec == std::errc::no_such_file_or_directory && !fs::exists(status);
}

bool ValidateDestinations(const fs::path& root, const std::vector<PendingFile>& files,
                          std::string& error) {
  // Reject symlinks in every path component during planning; the transaction
  // performs its own destination checks before installation.
  for (const auto& file : files) {
    const auto relative = file.path.lexically_normal().lexically_relative(root);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
      error = "Output escapes the project: " + file.path.string();
      return false;
    }
    fs::path current = root;
    for (const auto& part : relative) {
      current /= part;
      std::error_code ec;
      const auto status = fs::symlink_status(current, ec);
      if (ec && ec != std::errc::no_such_file_or_directory) {
        error = "Cannot inspect output path: " + current.string();
        return false;
      }
      if (!ec && fs::is_symlink(status)) {
        error = "Output path contains a symlink: " + current.string();
        return false;
      }
      if (current == file.path) {
        if (file.allowReplace ? (ec || !fs::is_regular_file(status))
                              : ec != std::errc::no_such_file_or_directory) {
          error = "Output path conflicts with an existing file: " + current.string();
          return false;
        }
      } else if (!ec && !fs::is_directory(status)) {
        error = "Output parent is not a directory: " + current.string();
        return false;
      }
    }
  }
  return true;
}

std::string CMakeQuoted(const fs::path& path) {
  return "\"" + path.generic_string() + "\"";
}

std::string CMakeList(std::string_view command, std::string_view target,
                      const std::vector<std::string>& values) {
  if (values.empty())
    return {};
  std::string text = "\n" + std::string(command) + "(" + std::string(target) + " PRIVATE";
  for (const auto& value : values)
    text += " \"" + value + "\"";
  text += ")\n";
  return text;
}

bool RenderGame(std::string& text, const ConversionAnalysis& analysis) {
  // Only the analyzer's restricted drawing loop is transplanted; the host owns
  // window creation and frame boundaries in the generated game callback.
  if (analysis.lifecycle != ConversionLifecycle::RaylibApplication)
    return true;
  const auto name = text.find("void OnDraw(");
  if (name == std::string::npos)
    return false;
  const auto open = text.find('{', name);
  const auto close = text.find('}', open);
  if (open == std::string::npos || close == std::string::npos ||
      text.substr(open, close - open).find("ClearBackground(BLACK)") == std::string::npos)
    return false;
  text.replace(open + 1, close - open - 1, "\n    (void)state;\n\n" + analysis.drawCalls + "\n");
  return true;
}

bool PlanConversion(const ConversionAnalysis& analysis, const fs::path& templateRoot,
                    ConversionPlan& plan) {
  // Analyze first, then assemble all writes before backup or transaction begins.
  const auto& root = analysis.projectRoot;
  const auto& original = analysis.targets.front();
  const bool library = original.type != ConversionProjectType::Executable;
  plan.notes.push_back(
      "Original C++ standard: C++" + std::to_string(analysis.cppStandard) +
      (library ? "; preserved on the original library target." : "; generated Game uses C++20."));
  const std::string hostTarget = library && analysis.projectName == original.name
                                     ? analysis.projectName + "Host"
                                     : analysis.projectName;
  if (hostTarget == "Game" || hostTarget == original.name && library) {
    plan.error = "Generated host target conflicts with the original library.";
    return false;
  }
  if (!SafeMissing(root / "levye.project") || !SafeMissing(root / "Source/CMakeLists.txt") ||
      !SafeMissing(root / "CMakeLists.levye-original.txt")) {
    plan.error = "A generated project or original-CMake backup path already exists.";
    return false;
  }
  const fs::path gameFile = SafeMissing(root / "Source/Game.cpp")
                                ? fs::path("Source/Game.cpp")
                                : fs::path("Source/LevyeConvertedGame.cpp");
  const fs::path hostFile = SafeMissing(root / "Source/Main.cpp")
                                ? fs::path("Source/Main.cpp")
                                : fs::path("Source/LevyeHost.cpp");
  if (!SafeMissing(root / gameFile) || !SafeMissing(root / hostFile)) {
    plan.error = "Generated source filename conflicts with an existing file.";
    return false;
  }

  std::string cmake, manifest, config, game, host, ignore, assetMarker;
  if (!ReadRegular(templateRoot / "CMakeLists.txt", cmake) ||
      !ReadRegular(templateRoot / "Source/CMakeLists.txt", manifest) ||
      !ReadRegular(templateRoot / "levye.project", config) ||
      !ReadRegular(templateRoot / "Source/Game.cpp", game) ||
      !ReadRegular(templateRoot / "Source/Main.cpp", host) ||
      !ReadRegular(templateRoot / ".gitignore", ignore) ||
      !ReadRegular(templateRoot / "Assets/.empty", assetMarker)) {
    plan.error = "A required LevyeKit project template file is missing.";
    return false;
  }
  cmake = ProjectGenerator::RenderText(std::move(cmake), analysis.projectName, hostTarget,
                                       "@LEVYE_ROOT@");
  config = ProjectGenerator::RenderText(std::move(config), analysis.projectName, hostTarget, {});
  game = ProjectGenerator::RenderText(std::move(game), analysis.projectName, hostTarget, {});
  const std::string portableRoot =
      "if(NOT LEVYE_ROOT)\n"
      "    if(DEFINED ENV{LEVYE_ROOT})\n"
      "        set(LEVYE_ROOT \"$ENV{LEVYE_ROOT}\")\n"
      "    else()\n"
      "        message(FATAL_ERROR \"Set LEVYE_ROOT or use levye build.\")\n"
      "    endif()\n"
      "endif()";
  if (!ReplaceOnce(cmake, "set(\n    LEVYE_ROOT\n    \"@LEVYE_ROOT@\"\n)", portableRoot) ||
      !ReplaceOnce(cmake, "${CMAKE_CURRENT_SOURCE_DIR}/Source/Game.cpp",
                   "${CMAKE_CURRENT_SOURCE_DIR}/" + gameFile.generic_string()) ||
      !ReplaceOnce(cmake, "    Source/Main.cpp\n)", "    " + hostFile.generic_string() + "\n)")) {
    plan.error = "Current CMake template has an unsupported layout.";
    return false;
  }
  if (!RenderGame(game, analysis)) {
    plan.error = "Current game template has an unsupported drawing callback.";
    return false;
  }
  if (!library) {
    std::string additional;
    for (const auto& source : original.sources)
      if (source != analysis.entryPoint)
        additional += "    \"${CMAKE_CURRENT_SOURCE_DIR}/" + source.generic_string() + "\"\n";
    if (!additional.empty() &&
        !ReplaceOnce(manifest, "list(APPEND LEVYE_GAME_SOURCES\n)",
                     "list(APPEND LEVYE_GAME_SOURCES\n" + additional + ")")) {
      plan.error = "Current source manifest template has an unsupported layout.";
      return false;
    }
  }
  if (analysis.lifecycle == ConversionLifecycle::RaylibApplication) {
    if (analysis.windowHeight > analysis.windowWidth &&
        !ReplaceOnce(config, "orientation = \"landscape\"", "orientation = \"portrait\"")) {
      plan.error = "Current project manifest template has an unsupported orientation layout.";
      return false;
    }
    if (!ReplaceOnce(config, "window_width = 1280",
                     "window_width = " + std::to_string(analysis.windowWidth)) ||
        !ReplaceOnce(config, "window_height = 720",
                     "window_height = " + std::to_string(analysis.windowHeight)) ||
        !ReplaceOnce(config, "logical_width = 1280",
                     "logical_width = " + std::to_string(analysis.windowWidth)) ||
        !ReplaceOnce(config, "logical_height = 720",
                     "logical_height = " + std::to_string(analysis.windowHeight)) ||
        !ReplaceOnce(config, "target_fps = 60",
                     "target_fps = " + std::to_string(analysis.targetFPS)) ||
        !ReplaceOnce(config, "resizable = true", "resizable = false")) {
      plan.error = "Current project manifest template has an unsupported window layout.";
      return false;
    }
    plan.notes.push_back(
        "InitWindow/CloseWindow and BeginDrawing/EndDrawing become host lifecycle calls.");
    plan.notes.push_back(
        "Validated drawing calls move to GameAPI.OnDraw; OnUpdate and OnFixedUpdate are empty.");
  } else {
    plan.notes.push_back(
        "Original library remains a separate CMake target; the generated game is a starter "
        "module.");
  }
  const std::string assetPath = analysis.assetDirectory.generic_string();

  if (assetPath != "Assets") {
    // Let the TOML formatter escape quotes and special characters in asset paths.
    const toml::table assetSetting{{"assets", assetPath}};
    std::ostringstream serialized;
    serialized << toml::toml_formatter{assetSetting};

    std::string setting = serialized.str();
    while (!setting.empty() && (setting.back() == '\n' || setting.back() == '\r'))
      setting.pop_back();

    if (!ReplaceOnce(config, "assets = \"Assets\"", setting)) {
      plan.error = "Current project manifest template has an unsupported assets setting.";
      return false;
    }
  }

  try {
    // Confirm the serialized manifest has the intended value, not merely valid syntax.
    const auto parsed = toml::parse(config);
    const auto parsedAssets = parsed["paths"]["assets"].value<std::string>();

    if (!parsedAssets || *parsedAssets != assetPath) {
      plan.error = "Generated levye.project does not preserve the selected asset path.";
      return false;
    }
  } catch (const toml::parse_error&) {
    plan.error = "Generated levye.project is invalid.";
    return false;
  }

  if (library) {
    cmake += "\n# Preserved original library target.\nadd_library(" + original.name +
             (original.type == ConversionProjectType::StaticLibrary ? " STATIC\n" : " SHARED\n");
    for (const auto& source : original.sources)
      cmake += "    " + CMakeQuoted(source) + "\n";
    cmake += ")\n";
    cmake += "set_property(TARGET " + original.name + " PROPERTY CXX_STANDARD " +
             std::to_string(analysis.cppStandard) + ")\n";
    for (const auto& setting : original.cmakeSettings)
      cmake += setting + "\n";
    cmake += "add_dependencies(Game " + original.name + ")\n";
  } else {
    cmake += "\n# Preserved compile settings from the original raylib target.\n";
    cmake += CMakeList("target_include_directories", "Game", original.includeDirectories);
    cmake += CMakeList("target_compile_definitions", "Game", original.compileDefinitions);
    cmake += CMakeList("target_compile_options", "Game", original.compileOptions);
  }
  plan.files.push_back({root / "CMakeLists.levye-original.txt", analysis.originalCMake, false});
  plan.files.push_back({root / "CMakeLists.txt", std::move(cmake), true});
  plan.files.push_back({root / "levye.project", std::move(config), false});
  plan.files.push_back({root / "Source/CMakeLists.txt", std::move(manifest), false});
  plan.files.push_back({root / gameFile, std::move(game), false});
  plan.files.push_back({root / hostFile, std::move(host), false});
  if (SafeMissing(root / ".gitignore"))
    plan.files.push_back({root / ".gitignore", std::move(ignore), false});
  else if (fs::is_regular_file(fs::symlink_status(root / ".gitignore")))
    plan.preserved.emplace_back(".gitignore");
  else {
    plan.error = "Existing .gitignore is not a regular file.";
    return false;
  }
  if (analysis.assetDirectory == "Assets" && SafeMissing(root / "Assets"))
    plan.files.push_back({root / "Assets/.empty", std::move(assetMarker), false});
  else
    plan.preserved.push_back(analysis.assetDirectory);
  plan.preserved.push_back(analysis.entryPoint.empty() ? fs::path("Original library sources")
                                                       : analysis.entryPoint);
  std::string error;
  if (!ProjectIDE::Prepare(root, templateRoot, hostTarget, plan.files, plan.preserved, error)) {
    plan.error = error;
    return false;
  }
  if (!ValidateDestinations(root, plan.files, plan.error))
    return false;
  return true;
}

/** @brief Checks installed bytes and structural markers before a transaction completes. */
bool ValidateCommitted(const ConversionPlan& plan, const fs::path& root, std::string& error) {
  for (const auto& file : plan.files) {
    std::string actual;
    if (!ReadRegular(file.path, actual) || actual != file.content) {
      error = "Converted file failed validation: " + file.path.string();
      return false;
    }
  }
  std::string game, manifest, config;
  for (const auto& file : plan.files) {
    if (file.path.filename() == "levye.project")
      config = file.content;
    if (file.path.filename() == "CMakeLists.txt" && file.path.parent_path() == root / "Source")
      manifest = file.content;
    if (file.path.filename() == "Game.cpp" || file.path.filename() == "LevyeConvertedGame.cpp")
      game = file.content;
  }
  if (game.find("GetGameAPI()") == std::string::npos ||
      game.find("BindServices") == std::string::npos ||
      manifest.find("LEVYE_GENERATED_SOURCES_BEGIN") == std::string::npos) {
    error = "Generated game API or source manifest is incomplete.";
    return false;
  }
  try {
    const auto parsed = toml::parse(config);
    if (!parsed["project"]["template_version"].is_integer()) {
      error = "Generated project template version is missing.";
      return false;
    }
  } catch (const toml::parse_error&) {
    error = "Generated project configuration is invalid.";
    return false;
  }
  return true;
}

#ifdef LEVYE_WITH_EXPERIMENTAL_CONVERTER
int PreviewSemantic(ConversionAnalysis a, const fs::path& framework, const fs::path& assets,
                    bool check) {
  using namespace LevyeCLI;
  auto deny = [](const std::string& reason) {
    std::cerr << "[Levye] Semantic preview refused: " << reason << '\n';
    return 1;
  };
  for (const auto& e : a.errors)
    if (!e.starts_with("Unsupported CMake command: ") &&
        !e.starts_with("Unsupported CMake set() expression") &&
        !e.starts_with("Expected one literal C++ project") &&
        !e.starts_with("Supported projects must explicitly") &&
        !e.starts_with("No supported CMake project name") &&
        !e.starts_with("Expected exactly one executable") &&
        !e.starts_with("Unsupported arguments in CMake command "))
      return deny(e);
  const auto root = a.projectRoot;
  for (const auto& entry : fs::directory_iterator(root))
    if (entry.path().filename().string().starts_with(".levye-convert-backup"))
      return deny("Review existing conversion backup evidence first.");
  PreviewTarget target;
  std::string reason;
  if (!DiscoverPreviewTarget(a, target, reason))
    return deny(reason);
  a.errors.clear();
  InspectPreviewSources(a, target.source);
  InspectConversionAssets(a, assets);
  if (!SafeMissing(root / target.source.parent_path() / "raylib.h"))
    return deny("Local raylib.h could shadow the reviewed dependency.");
  if (!a.errors.empty())
    return deny(a.errors.front());
  const auto temp = fs::canonical(fs::temp_directory_path());
  auto outside = [&](const fs::path& p) {
    auto rel = p.lexically_relative(root);
    return !rel.empty() && *rel.begin() == "..";
  };
  if (!outside(temp))
    return deny("Temporary directory must be outside the project.");
  ClangSemanticRequest request;
  request.projectRoot = root;
  request.source = root / target.source;
  request.compiler = DiscoverClangExecutable().value_or(fs::path{});
  if (request.compiler.empty())
    return deny("Supported Clang 16-25 required.");
  const char* home = std::getenv("HOME");
  if (!home || !fs::path(home).is_absolute())
    return deny("Cannot locate reviewed raylib cache.");
  const auto include = fs::path(home) / ".cache/levye/dependencies/raylib/6.2/source/src";
  std::string digest;
  auto validDependency = [&] {
    std::string header;
    if (!fs::exists(include) || fs::canonical(include) != include || !outside(include) ||
        !ReadRegular(include / "raylib.h", header))
      return false;
    if (!digest.empty())
      return SHA256(header) == digest;
    std::istringstream lines(header);
    std::map<std::string, std::string> versions;
    const std::regex define(
        R"(^\s*#\s*define\s+(RAYLIB_VERSION(?:_MAJOR|_MINOR|_PATCH)?)\s+(\S+)\s*$)");
    for (std::string line; std::getline(lines, line);) {
      std::smatch m;
      if (std::regex_match(line, m, define) && !versions.emplace(m[1].str(), m[2].str()).second)
        return false;
    }
    if (versions["RAYLIB_VERSION"] != "\"6.2\"" || versions["RAYLIB_VERSION_MAJOR"] != "6" ||
        versions["RAYLIB_VERSION_MINOR"] != "2" || versions["RAYLIB_VERSION_PATCH"] != "0")
      return false;
    digest = SHA256(header);
    return true;
  };
  if (!validDependency())
    return deny("Expected reviewed raylib 6.2 header in " + include.string());
  request.includeDirectories = {include};
  auto semantic = AnalyzeWithClang(request);
  if (!semantic.success)
    return deny(semantic.error + " " + semantic.diagnostics);
  std::map<fs::path, std::string> inputs;
  for (const auto& [path, hash] : semantic.model.quotedHeaderSha256)
    inputs.emplace(path, hash);
  if (inputs[include / "raylib.h"] != digest)
    return deny("Missing verified raylib include");
  for (const auto& h : target.headers)
    if (!inputs.contains(root / h) || !SafeMissing(root / h.parent_path() / "raylib.h"))
      return deny("Header registration or dependency mismatch: " + h.string());
  if (inputs.size() != target.headers.size() + 1)
    return deny("Unexpected header dependency");
  auto identity = ResolveSemanticIdentities(request, semantic.model);
  if (!identity.error.empty())
    return deny(identity.error);
  auto plan = PlanNativeMigration(request, a, semantic.model, identity);
  if (plan.projectName != target.project || plan.targetName != target.name)
    return deny("Static project and application identities disagree");
  if (plan.readiness != MigrationReadiness::IsolatedGenerationReady)
    return deny(plan.blockers.empty() ? "Lifecycle requires manual review" : plan.blockers.front());
  auto source = GenerateMigrationSource(plan);
  if (!source.success)
    return deny(source.error);
  std::random_device random;
  auto path = temp / ("levye-preview-" + std::to_string(random()) + "-" + std::to_string(random()));
  if (!fs::create_directory(path))
    return deny("Cannot reserve private preview directory.");
  struct Workspace {
    fs::path path;
    ~Workspace() {
      std::error_code ec;
      fs::remove_all(path, ec);
    }
  } workspace{path};
  fs::permissions(path, fs::perms::owner_all);
  auto generated = path / "project";
  auto project =
      GenerateMigrationProject(plan, source, generated, framework / "Templates/Default", framework);
  if (!project.success)
    return deny(project.error);
  auto snapshot = CaptureSemanticFreshness(plan, root, generated);
  std::string error;
  if (!snapshot.error.empty())
    return deny(snapshot.error);
  if (!ValidateDestinations(root, snapshot.inventory.writes, error) ||
      !RevalidateSemanticFreshness(plan, snapshot, error))
    return deny(error);
  PreviewTarget current;
  if (!DiscoverPreviewTarget(a, current, reason) || current != target || !validDependency())
    return deny("Build or dependency evidence changed.");
  std::cout << "[Levye] Semantic migration preview (publication disabled)\n";
  std::cout << "Target " << target.name << " from " << target.source << '\n';
  for (auto& w : plan.warnings)
    std::cout << "Warning: " << w << '\n';
  for (auto& w : project.warnings)
    std::cout << "Warning: " << w << '\n';
  for (auto& op : plan.hostOperations)
    std::cout << op << '\n';
  for (auto& file : snapshot.inventory.writes)
    std::cout << (file.allowReplace ? "MODIFY " : "CREATE ") << file.path.lexically_relative(root)
              << '\n';
  std::cout << "PRESERVE " << plan.source << " and assets in " << plan.assetDirectory << '\n';
  for (auto& h : plan.headerSha256)
    std::cout << "PRESERVE " << h.first << '\n';
  for (auto& f : snapshot.inventory.preserved)
    std::cout << "PRESERVE " << f << '\n';
  return check ? 2 : 0;
}
#endif
}  // namespace

int ConvertCommand::Execute(const fs::path& projectDirectory, const fs::path& frameworkRoot,
                            bool dryRun, bool check, const fs::path& assetOverride,
                            const fs::path& cmakeBuildDirectory) {
  const auto analysis = ProjectAnalyzer::Analyze(projectDirectory, assetOverride);
  std::cout << "[Levye] Conversion analysis\n"
            << "[Levye] Project: " << analysis.projectRoot << '\n';
  if (!cmakeBuildDirectory.empty()) {
    auto configured = ReadCMakeFileAPI(analysis.projectRoot, cmakeBuildDirectory);
    if (!configured.error.empty()) {
      std::cerr << "[Levye] File API: " << configured.error << '\n';
      return 1;
    }
    std::cout << "[Levye] Configured CMake File API discovery (read-only)\n"
              << "[Levye] Source: " << configured.sourceDirectory << '\n'
              << "[Levye] Build: " << configured.binaryDirectory << '\n';
    for (const auto& name : configured.projects)
      std::cout << "[Levye] Configured project: " << name << '\n';
    for (const auto& target : configured.targets) {
      std::cout << "[Levye] Configured target [" << target.configuration << "]: " << target.name
                << " (" << target.type << ", " << target.sources.size() << " sources, "
                << target.dependencies.size() << " dependencies; project " << target.project
                << "; source " << target.sourceDirectory << "; build " << target.binaryDirectory
                << ")\n";
      for (const auto& group : target.compileGroups)
        std::cout << "[Levye]   " << group.language << " standard "
                  << (group.standard.empty() ? "unknown" : group.standard) << ", "
                  << group.includes.size() << " includes, " << group.definitions.size()
                  << " definitions, " << group.options.size() << " option fragments\n";
      for (const auto& source : target.sources)
        if (source.generated || source.ownership == "external dependency")
          std::cout << "[Levye]   Source " << source.path << " [" << source.ownership << "]\n";
      for (const auto& dependency : target.dependencies)
        std::cout << "[Levye]   Depends on " << dependency << '\n';
    }
    if (!analysis.projectName.empty() &&
        std::find(configured.projects.begin(), configured.projects.end(), analysis.projectName) ==
            configured.projects.end()) {
      configured.facts.push_back({"project", analysis.projectName,
                                  "absent from configured project list", DiscoveryState::Conflict});
      std::cout << "[Levye] Discovery conflict: static project " << analysis.projectName
                << " is absent from the configured project list.\n";
    }
    if (analysis.cppStandard != 0)
      for (const auto& target : configured.targets)
        for (const auto& group : target.compileGroups)
          if (group.language == "CXX" && !group.standard.empty() &&
              group.standard != std::to_string(analysis.cppStandard)) {
            configured.facts.push_back(
                {"standard", target.name, group.standard, DiscoveryState::Conflict});
            std::cout << "[Levye] Discovery conflict: static C++" << analysis.cppStandard
                      << " differs from configured " << target.name << " C++" << group.standard
                      << ". Review target-specific settings.\n";
          }
    for (const auto& warning : configured.warnings)
      std::cout << "[Levye] Configured discovery warning: " << warning << '\n';
    std::cout << "[Levye] Configured targets do not change automatic conversion eligibility.\n";
  }
  if (analysis.alreadyLevyeKit) {
    std::cout << "[Levye] Already a LevyeKit project. Use levye upgrade.\n";
    return 0;
  }
  for (const auto& finding : analysis.findings)
    std::cout << "[Levye] " << (finding.requiresAdapter ? "Adapter required" : "Detected") << " ["
              << finding.category << "]: " << finding.detail << '\n';
  for (const auto& warning : analysis.warnings)
    std::cout << "[Levye] Warning: " << warning << '\n';
  std::cout << "[Levye] Warning: Original raylib version: "
            << (analysis.requestedRaylibVersion.empty() ? "unknown"
                                                        : analysis.requestedRaylibVersion)
            << "; converted projects use LevyeKit raylib 6.2. Review API compatibility.\n";
  if (!analysis.CanConvert()) {
    try {
      if ((check || dryRun) && !analysis.projectRoot.empty() &&
          !analysis.requestedRaylibVersion.empty()) {
#ifdef LEVYE_WITH_EXPERIMENTAL_CONVERTER
        return PreviewSemantic(analysis, frameworkRoot, assetOverride, check);
#else
        std::cerr << "[Levye] Experimental semantic preview is disabled. Configure with "
                     "-DLEVYE_WITH_EXPERIMENTAL_CONVERTER=ON for preview only.\n";
#endif
      }
    } catch (const std::exception& e) {
      std::cerr << "[Levye] Semantic preview refused: " << e.what() << '\n';
      return 1;
    }
    for (const auto& error : analysis.errors)
      std::cerr << "[Levye] Unsupported: " << error << '\n';
    std::cout << "[Levye] Adapter workflow: preserve the original build and sources; "
                 "identify one game target and its dependencies, then move window, audio, "
                 "and frame ownership to the LevyeKit host. Map game update and drawing "
                 "to GameAPI callbacks and verify resource lifetime across reload. "
                 "Retain native platform integrations through reviewed build adapters.\n";
    return 1;
  }
  const auto& target = analysis.targets.front();
  std::cout << "[Levye] Name: " << analysis.projectName << '\n'
            << "[Levye] Target: " << target.name << " (" << target.sources.size()
            << " source files)\n"
            << "[Levye] C++ standard: C++" << analysis.cppStandard << '\n'
            << "[Levye] Assets: " << analysis.assetDirectory.generic_string() << '\n'
            << "[Levye] Type: "
            << (target.type == ConversionProjectType::Executable      ? "raylib executable"
                : target.type == ConversionProjectType::StaticLibrary ? "static library"
                                                                      : "shared library")
            << '\n';
  for (const auto& source : target.sources)
    std::cout << "[Levye] Source: " << source.generic_string() << '\n';
  for (const auto& dependency : target.dependencies)
    std::cout << "[Levye] Dependency: " << dependency << '\n';
  ConversionPlan plan;
  if (!PlanConversion(analysis, frameworkRoot / "Templates/Default", plan)) {
    std::cerr << "[Levye] Unsupported: " << plan.error << '\n';
    return 1;
  }
  std::cout << "[Levye] Conversion plan:\n";
  for (const auto& file : plan.files)
    std::cout << "  " << (file.allowReplace ? "MODIFY  " : "CREATE  ")
              << file.path.lexically_relative(analysis.projectRoot).generic_string() << '\n';
  for (const auto& path : plan.preserved)
    std::cout << "  PRESERVE  " << path.generic_string() << '\n';
  for (const auto& note : plan.notes)
    std::cout << "[Levye] " << note << '\n';
  std::cout << "[Levye] Applied conversion keeps a SHA-256 backup; use "
               "levye convert --rollback before editing generated files.\n";
  std::cout << "[Levye] Status: Ready for conversion\n";
  if (check)
    return 2;
  if (dryRun) {
    std::cout << "[Levye] No files modified.\n";
    return 0;
  }
  std::string error;
  fs::path backup;
  if (!SaveConversionBackup(analysis.projectRoot, plan.files, backup, error, BackupOwner::Strict)) {
    if (!backup.empty()) {
      std::error_code cleanupError;
      fs::remove_all(backup, cleanupError);
      if (cleanupError)
        error += "; could not remove incomplete backup: " + backup.string();
    }
    std::cerr << "[Levye] Conversion failed: " << error << '\n';
    return 1;
  }
  if (!CommitFiles(analysis.projectRoot, plan.files, error, nullptr,
                   [&](std::string& validationError) {
                     return ValidateCommitted(plan, analysis.projectRoot, validationError);
                   })) {
    // Retain the persistent backup when the transaction cannot fully undo its writes.
    if (error.find("rollback incomplete") == std::string::npos) {
      std::error_code cleanupError;
      fs::remove_all(backup, cleanupError);
      if (cleanupError)
        error += "; could not remove unused backup: " + backup.string();
    }
    std::cerr << "[Levye] Conversion failed: " << error << '\n';
    return 1;
  }
  std::cout << "[Levye] Conversion backup: " << backup << '\n';
  std::cout << "[Levye] Conversion completed (structural validation; build not run).\n";
  return 0;
}

int ConvertCommand::Rollback(const fs::path& projectDirectory) {
  std::string error;
  fs::path selectedBackup;
  BackupOwnershipState owner = BackupOwnershipState::Invalid;
  if (!SelectRollbackRoute(projectDirectory, selectedBackup, owner, error)) {
    std::cerr << "[Levye] Rollback failed: " << error << '\n';
    return 1;
  }
  if (owner == BackupOwnershipState::SemanticOwned) {
#ifdef LEVYE_CLI_NO_SEMANTIC_EXECUTION
    std::cerr << "[Levye] Semantic rollback and recovery unavailable. Backup retained.\n";
    return 1;
#else
    const auto trustedRoot = fs::canonical(projectDirectory);
    const auto classified = LevyeCLI::ClassifySemanticRecovery(trustedRoot, selectedBackup);
    if (classified.state == LevyeCLI::SemanticRecoveryState::Completed ||
        classified.state == LevyeCLI::SemanticRecoveryState::SemanticRollbackStarted ||
        classified.state == LevyeCLI::SemanticRecoveryState::SemanticRollbackCompleted) {
      const auto plan = LevyeCLI::PlanCompletedSemanticRollback(trustedRoot, selectedBackup);
      const auto result = LevyeCLI::RollbackCompletedSemanticPublication(plan);
      if (result.alreadyCompleted) {
        std::cout << "[Levye] Semantic conversion already rolled back. Backup retained.\n";
        return 0;
      }
      if (!result.success) {
        std::cerr << "[Levye] Semantic rollback failed: " << result.error << '\n';
        return 1;
      }
      std::cout << "[Levye] Semantic conversion rolled back. Backup retained.\n";
      return 0;
    }
    if (classified.state == LevyeCLI::SemanticRecoveryState::StartedIncomplete ||
        classified.state == LevyeCLI::SemanticRecoveryState::RecoveryStartedIncomplete ||
        classified.state == LevyeCLI::SemanticRecoveryState::RecoveryCompleted) {
      const auto result = LevyeCLI::RecoverSemanticPublication(trustedRoot, selectedBackup);
      if (result.alreadyCompleted) {
        std::cout
            << "[Levye] Interrupted semantic publication already recovered. Backup retained.\n";
        return 0;
      }
      if (!result.success) {
        std::cerr << "[Levye] Semantic recovery failed: " << result.error << '\n';
        return 1;
      }
      std::cout << "[Levye] Interrupted semantic publication recovered. Backup retained.\n";
      return 0;
    }
    std::cerr << "[Levye] Semantic rollback refused: "
              << (classified.reason.empty() ? "transaction is not eligible" : classified.reason)
              << '\n';
    return 1;
#endif
  }
  if (!RollbackConversion(projectDirectory, error)) {
    std::cerr << "[Levye] Rollback failed: " << error << '\n';
    return 1;
  }
  std::cout << "[Levye] Conversion files restored. Backup retained.\n";
  return 0;
}

}  // namespace Levye
