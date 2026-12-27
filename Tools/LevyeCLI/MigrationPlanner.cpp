#include "MigrationPlanner.hpp"

#include "SHA256.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <set>
#include <sstream>

namespace LevyeCLI {
namespace {

/** @brief Reads only bounded original source bytes; an empty result is never accepted as evidence. */
std::string Read(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream)
    return {};
  stream.seekg(0, std::ios::end);
  const auto size = stream.tellg();
  if (size < 0 || size > 2 * 1024 * 1024)
    return {};
  stream.seekg(0);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/** @brief Checks a Clang half-open range against the original byte sequence. */
bool InRange(const SemanticRange& range, const std::string& bytes) {
  return range.valid && range.begin < range.end && range.end <= bytes.size();
}

/** @brief Finds a compiler-observed call within one ordered statement. */
bool HasCall(const SemanticStatement& statement, const std::string& name) {
  return std::find(statement.calls.begin(), statement.calls.end(), name) != statement.calls.end();
}

/** @brief Escapes deterministic JSON text without rewriting source bytes. */
std::string Escape(const std::string& value) {
  std::string out;
  for (unsigned char c : value) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else if (c < 32)
      out += '?';
    else
      out += static_cast<char>(c);
  }
  return out;
}

/** @brief Splits a bounded literal call's arguments without evaluating C++ expressions. */
std::vector<std::string> Arguments(const std::string& statement, const std::string& call) {
  const auto start = statement.find(call + "(");
  if (start == std::string::npos)
    return {};
  std::vector<std::string> values;
  std::string value;
  bool quoted = false;
  bool escaped = false;
  for (std::size_t pos = start + call.size() + 1; pos < statement.size(); ++pos) {
    const char c = statement[pos];
    if (escaped) {
      value += c;
      escaped = false;
      continue;
    }
    if (quoted && c == '\\') {
      value += c;
      escaped = true;
      continue;
    }
    if (c == '"')
      quoted = !quoted;
    if (!quoted && (c == ',' || c == ')')) {
      const auto first = value.find_first_not_of(" \t\r\n");
      const auto last = value.find_last_not_of(" \t\r\n");
      values.push_back(first == std::string::npos ? "" : value.substr(first, last - first + 1));
      value.clear();
      if (c == ')')
        return values;
    } else
      value += c;
  }
  return {};
}

/** @brief Accepts only literal or identity-verified integral window parameters. */
int VerifiedInteger(const std::string& token, const IdentityResult& identity) {
  int result = 0;
  const auto parsed = std::from_chars(token.data(), token.data() + token.size(), result);
  if (parsed.ec == std::errc{} && parsed.ptr == token.data() + token.size())
    return result;
  for (const auto& constant : identity.constants) {
    if (constant.verified && constant.name == token) {
      const auto converted = std::from_chars(constant.value.data(),
                                             constant.value.data() + constant.value.size(), result);
      if (converted.ec == std::errc{} &&
          converted.ptr == constant.value.data() + constant.value.size())
        return result;
    }
  }
  return 0;
}

/** @brief Captures a statement only when its source extent is valid. */
void Append(std::vector<PlannedStatement>& destination, const SemanticStatement& statement,
            const std::string& callback, const std::string& bytes, MigrationPlan& plan) {
  if (!InRange(statement.range, bytes)) {
    plan.blockers.push_back("Invalid source byte range in " + callback);
    return;
  }
  destination.push_back(
      {callback, statement.kind, statement.range,
       bytes.substr(statement.range.begin, statement.range.end - statement.range.begin)});
}

}  // namespace

MigrationPlan PlanNativeMigration(const ClangSemanticRequest& request,
                                  const Levye::ConversionAnalysis& discovery,
                                  const SemanticModel& semantic, const IdentityResult& identity) {
  MigrationPlan plan;
  plan.projectRoot = request.projectRoot;
  plan.source = request.source;
  plan.compiler = request.compiler;
  plan.cppStandard = request.cppStandard;
  plan.projectName = discovery.projectName;
  plan.targetName = discovery.observedTargets.size() == 1 ? discovery.observedTargets.front() : "";
  std::set<std::string> applicationTargets;
  // The conservative converter only records root targets; static discovery also sees nested targets.
  for (const auto& fact : discovery.discoveryFacts) {
    if (fact.category == "project" && plan.projectName.empty()) {
      const auto colon = fact.value.find(": ");
      const auto end = fact.value.find(" (", colon == std::string::npos ? 0 : colon + 2);
      if (colon != std::string::npos && end != std::string::npos)
        plan.projectName = fact.value.substr(colon + 2, end - colon - 2);
    }
    if (fact.category == "target") {
      const auto application = fact.value.find(": application ");
      if (application != std::string::npos)
        applicationTargets.insert(fact.value.substr(application + 14));
    }
    plan.discoveryEvidence.push_back(fact.category + ": " + fact.value);
  }
  if (discovery.observedTargets.empty() && applicationTargets.size() == 1)
    plan.targetName = *applicationTargets.begin();
  plan.originalRaylibVersion = discovery.requestedRaylibVersion;
  plan.assetDirectory = discovery.assetDirectory;
  plan.sourceSha256 = semantic.sourceSha256;
  plan.headerSha256 = semantic.quotedHeaderSha256;
  plan.semanticEvidence = {"Clang source SHA-256 " + semantic.sourceSha256,
                           "main loop count " + std::to_string(semantic.loopCount),
                           "identity probe count " + std::to_string(identity.probeCount)};
  plan.sourceExclusions.push_back(request.source);
  plan.callbacks = {
      {"BindServices", "void(const HostServices*)", "bind host services before other callbacks"},
      {"InitializeState", "void(void*)", "ordered persistent state initialization, once"},
      {"DestroyState", "void(void*)", "destroy persistent state after shutdown"},
      {"OnLoad", "void(void*)", "no gameplay state reset"},
      {"OnBeforeReload", "void(void*)", "no gameplay state reset"},
      {"OnAfterReload", "void(void*)", "preserve host-owned state"},
      {"OnUpdate", "void(void*, float)", "ordered frame update; ignore deltaTime"},
      {"OnFixedUpdate", "void(void*, float)", "no new fixed simulation"},
      {"OnDraw", "void(void*)", "ordered draw within host drawing context"},
      {"OnShutdown", "void(void*)", "review original cleanup; no state reset"}};
  plan.hostOperations = {
      "InitWindow -> host display configuration", "WindowShouldClose -> host loop",
      "BeginDrawing/EndDrawing -> host draw boundary", "CloseWindow -> host shutdown"};
  plan.warnings.push_back(
      "Game API v17 state-size compatibility must be reviewed before hot reload with a changed "
      "layout");
  if (plan.originalRaylibVersion.empty())
    plan.warnings.push_back("Original raylib version is unknown");
  else if (plan.originalRaylibVersion != "6.2")
    plan.warnings.push_back("Original raylib " + plan.originalRaylibVersion +
                            " is replaced by framework raylib 6.2");

  std::error_code error;
  const auto root = std::filesystem::weakly_canonical(request.projectRoot, error);
  const auto source = std::filesystem::weakly_canonical(request.source, error);
  if (error || source == root || source.native().rfind(root.native() + "/", 0) != 0 ||
      std::filesystem::is_symlink(request.source))
    plan.blockers.push_back("Source path is unsafe or outside the project");
  const auto bytes = Read(request.source);
  if (bytes.empty() || Levye::SHA256(bytes) != semantic.sourceSha256)
    plan.blockers.push_back("Source fingerprint changed or source is missing");
  const auto assetRoot = request.projectRoot / plan.assetDirectory;
  if (plan.assetDirectory.empty() || plan.assetDirectory.is_absolute() ||
      plan.assetDirectory.lexically_normal().string().find("..") != std::string::npos)
    plan.blockers.push_back("Selected asset directory is unsafe");
  else if (std::filesystem::exists(assetRoot)) {
    if (!std::filesystem::is_directory(assetRoot) || std::filesystem::is_symlink(assetRoot))
      plan.blockers.push_back("Selected asset directory is not a safe directory");
    else {
      std::error_code assetError;
      for (std::filesystem::recursive_directory_iterator entry(assetRoot, assetError), end;
           entry != end && !assetError; entry.increment(assetError)) {
        if (std::filesystem::is_symlink(entry->path()) || !entry->is_regular_file(assetError)) {
          plan.blockers.push_back("Unsupported asset entry: " + entry->path().string());
          continue;
        }
        const auto content = Read(entry->path());
        if (content.empty() || plan.assets.size() >= 256) {
          plan.blockers.push_back("Asset is empty, oversized or exceeds inventory limit");
          break;
        }
        plan.assets.push_back(
            {std::filesystem::relative(entry->path(), assetRoot), Levye::SHA256(content)});
      }
      if (assetError)
        plan.blockers.push_back("Asset directory enumeration failed");
      std::sort(plan.assets.begin(), plan.assets.end(), [](const auto& left, const auto& right) {
        return left.relativePath < right.relativePath;
      });
    }
  }
  // Preserve only literal source includes observed before main; quoted files are separately fingerprinted.
  const auto prefix = bytes.substr(0, std::min(semantic.mainRange.begin, bytes.size()));
  std::istringstream lines(prefix);
  std::string line;
  while (std::getline(lines, line)) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line.compare(first, 8, "#include") != 0)
      continue;
    auto directive = line.substr(first);
    if (!directive.empty() && directive.back() == '\r')
      directive.pop_back();
    if (directive.find('"') == std::string::npos && directive.find('<') == std::string::npos)
      plan.blockers.push_back("Nonliteral source include requires review");
    else
      plan.requiredIncludes.push_back(directive);
  }
  for (const auto& [header, fingerprint] : plan.headerSha256) {
    const auto canonicalHeader = std::filesystem::weakly_canonical(header, error);
    bool reviewed = !error && canonicalHeader.native().rfind(root.native() + "/", 0) == 0;
    auto checkRoot = [&](const std::filesystem::path& includeRoot) {
      std::error_code pathError;
      const auto canonicalRoot = std::filesystem::weakly_canonical(includeRoot, pathError);
      if (!pathError && canonicalHeader.native().rfind(canonicalRoot.native() + "/", 0) == 0)
        reviewed = true;
    };
    for (const auto& includeRoot : request.includeDirectories)
      checkRoot(includeRoot);
    for (const auto& includeRoot : request.reviewedExternalIncludeRoots)
      checkRoot(includeRoot);
    if (std::filesystem::is_symlink(header) || !reviewed || Read(header).empty() ||
        Levye::SHA256(Read(header)) != fingerprint)
      plan.blockers.push_back("Required header fingerprint changed or header is missing: " +
                              header.string());
  }
  if (identity.error.size())
    plan.blockers.push_back(identity.error);
  if (plan.targetName.empty() || applicationTargets.size() > 1 ||
      discovery.observedTargets.size() > 1)
    plan.blockers.push_back("Exactly one statically identified application target is required");
  if (plan.projectName.empty())
    plan.blockers.push_back("Project identity is unresolved");
  if (semantic.loopCount != 1 || !semantic.mainRange.valid)
    plan.blockers.push_back("Expected one verified main frame loop");
  if (std::find(semantic.calls.begin(), semantic.calls.end(), "WindowShouldClose") ==
      semantic.calls.end())
    plan.blockers.push_back("Host frame-loop boundary is not verified");
  for (const auto& state : identity.state) {
    PlannedState planned;
    planned.identity = state;
    const auto found =
        std::find_if(semantic.declarations.begin(), semantic.declarations.end(),
                     [&](const auto& item) { return item.id == state.declarationId; });
    if (found == semantic.declarations.end() || !InRange(found->range, bytes) ||
        found->name != state.name || found->type != state.spelledType ||
        found->range.begin != state.declarationRange.begin ||
        found->range.end != state.declarationRange.end) {
      plan.blockers.push_back("State declaration evidence is missing: " + state.name);
    } else {
      planned.declarationSource =
          bytes.substr(found->range.begin, found->range.end - found->range.begin);
      planned.initializerRange = found->initializerRange;
      if (found->initializerRange.valid) {
        if (!InRange(found->initializerRange, bytes))
          plan.blockers.push_back("Invalid state initializer range: " + state.name);
        else
          planned.initializerSource =
              bytes.substr(found->initializerRange.begin,
                           found->initializerRange.end - found->initializerRange.begin);
      }
    }
    plan.state.push_back(std::move(planned));
  }
  if (plan.state.empty())
    plan.blockers.push_back("No verified persistent state declarations");
  for (const auto& state : plan.state)
    if (state.identity.status != IdentityStatus::VerifiedPrimitive &&
        state.identity.status != IdentityStatus::VerifiedValueRecord)
      plan.blockers.push_back("Persistent state identity is unverified: " + state.identity.name);

  bool window = false, fps = false;
  for (const auto& statement : semantic.initialization) {
    if (!InRange(statement.range, bytes)) {
      plan.blockers.push_back("Invalid initialization range");
      continue;
    }
    const auto text =
        bytes.substr(statement.range.begin, statement.range.end - statement.range.begin);
    if (HasCall(statement, "InitWindow")) {
      const auto args = Arguments(text, "InitWindow");
      if (args.size() != 3 || args[2].size() < 2 || args[2].front() != '"' || args[2].back() != '"')
        plan.blockers.push_back(
            "InitWindow arguments require verified dimensions and a literal title");
      else {
        plan.windowWidth = VerifiedInteger(args[0], identity);
        plan.windowHeight = VerifiedInteger(args[1], identity);
        plan.windowTitle = args[2].substr(1, args[2].size() - 2);
        window = plan.windowWidth > 0 && plan.windowHeight > 0;
      }
      continue;
    }
    if (HasCall(statement, "SetTargetFPS")) {
      const auto args = Arguments(text, "SetTargetFPS");
      if (args.size() == 1)
        plan.targetFps = VerifiedInteger(args[0], identity);
      fps = plan.targetFps > 0;
      continue;
    }
    Append(plan.initialization, statement, "InitializeState", bytes, plan);
  }
  if (!window)
    plan.blockers.push_back("Window configuration is not verified");
  if (!fps)
    plan.warnings.push_back("Target FPS is not explicitly verified");

  bool inDraw = false, sawBegin = false, sawEnd = false;
  for (const auto& statement : semantic.frame) {
    if (HasCall(statement, "BeginDrawing")) {
      if (inDraw || sawBegin)
        plan.blockers.push_back("Ambiguous drawing boundary");
      inDraw = true;
      sawBegin = true;
      continue;
    }
    if (HasCall(statement, "EndDrawing")) {
      if (!inDraw || sawEnd)
        plan.blockers.push_back("Ambiguous drawing boundary");
      inDraw = false;
      sawEnd = true;
      continue;
    }
    Append(inDraw ? plan.drawing : plan.update, statement, inDraw ? "OnDraw" : "OnUpdate", bytes,
           plan);
  }
  if (!sawBegin || !sawEnd || inDraw)
    plan.blockers.push_back("Direct BeginDrawing/EndDrawing pair is required");
  if (plan.update.empty() || plan.drawing.empty())
    plan.blockers.push_back("Update and draw operations are required");
  for (const auto& statement : semantic.cleanup) {
    if (!HasCall(statement, "CloseWindow"))
      Append(plan.cleanup, statement, "OnShutdown", bytes, plan);
  }
  if (!plan.cleanup.empty())
    plan.warnings.push_back("Cleanup operations require manual ownership review");

  std::set<std::string> stateIds;
  for (const auto& state : plan.state) {
    stateIds.insert(state.identity.declarationId);
    if (!InRange(state.identity.declarationRange, bytes))
      plan.blockers.push_back("Invalid state declaration range: " + state.identity.name);
    else
      plan.rewrites.push_back(
          {request.source, state.identity.declarationRange, state.identity.declarationId,
           state.identity.declarationRange.begin, state.declarationSource,
           "extract declaration into GameState and retain ordered initialization",
           "verified state identity " + state.identity.name});
  }
  for (const auto& reference : semantic.references) {
    if (!stateIds.contains(reference.declarationId))
      continue;
    if (reference.range.spellingBegin && !reference.range.spellingBegin->file.empty()) {
      std::error_code locationError;
      if (std::filesystem::weakly_canonical(reference.range.spellingBegin->file, locationError) !=
              source ||
          locationError) {
        plan.blockers.push_back("State reference originates in a header: " + reference.name);
        continue;
      }
    }
    if (!reference.resolved || !InRange(reference.range, bytes) || reference.range.macroExpanded) {
      plan.blockers.push_back("Unsafe state reference or macro rewrite: " + reference.name);
      continue;
    }
    const auto original =
        bytes.substr(reference.range.begin, reference.range.end - reference.range.begin);
    if (original != reference.name) {
      plan.blockers.push_back("State reference spelling disagrees with semantic identity: " +
                              reference.name);
      continue;
    }
    const auto declared = std::find_if(plan.state.begin(), plan.state.end(), [&](const auto& item) {
      return item.identity.declarationId == reference.declarationId;
    });
    plan.rewrites.push_back({request.source, reference.range, reference.declarationId,
                             declared->identity.declarationRange.begin, original,
                             "qualify as GameState member",
                             "verified declaration identity for " + reference.name});
  }
  std::sort(plan.rewrites.begin(), plan.rewrites.end(),
            [](const auto& a, const auto& b) { return a.range.begin < b.range.begin; });
  for (std::size_t index = 1; index < plan.rewrites.size(); ++index)
    if (plan.rewrites[index - 1].range.end > plan.rewrites[index].range.begin)
      plan.blockers.push_back("Overlapping state reference rewrite ranges");
  if (plan.blockers.empty())
    plan.readiness = plan.cleanup.empty() ? MigrationReadiness::IsolatedGenerationReady
                                          : MigrationReadiness::ReviewOnly;
  else
    plan.readiness = MigrationReadiness::Blocked;
  return plan;
}

std::string SerializeMigrationPlanJson(const MigrationPlan& plan) {
  std::ostringstream out;
  out << "{\n  \"schema\": " << plan.schemaVersion << ",\n  \"project\": \""
      << Escape(plan.projectName) << "\",\n  \"target\": \"" << Escape(plan.targetName)
      << "\",\n  \"project_root\": \"" << Escape(plan.projectRoot.string())
      << "\",\n  \"compiler\": \"" << Escape(plan.compiler.string())
      << "\",\n  \"cpp_standard\": \"" << Escape(plan.cppStandard) << "\",\n  \"source\": \""
      << Escape(plan.source.string()) << "\",\n  \"source_sha256\": \"" << plan.sourceSha256
      << "\",\n  \"original_raylib\": \"" << Escape(plan.originalRaylibVersion)
      << "\",\n  \"inspected_raylib\": \"" << plan.inspectedRaylibVersion
      << "\",\n  \"window\": {\"width\": " << plan.windowWidth
      << ", \"height\": " << plan.windowHeight << ", \"title\": \"" << Escape(plan.windowTitle)
      << "\", \"fps\": " << plan.targetFps << "},\n  \"readiness\": \""
      << (plan.readiness == MigrationReadiness::IsolatedGenerationReady
              ? "isolated_generation_ready"
          : plan.readiness == MigrationReadiness::ReviewOnly ? "review_only"
                                                             : "blocked")
      << "\",\n  \"production_eligible\": false,\n";
  auto strings = [&out](const char* key, const auto& values) {
    out << "  \"" << key << "\": [";
    for (std::size_t i = 0; i < values.size(); ++i) {
      if (i)
        out << ", ";
      out << "\"" << Escape(values[i]) << "\"";
    }
    out << "]";
  };
  strings("warnings", plan.warnings);
  out << ",\n";
  strings("blockers", plan.blockers);
  out << ",\n";
  strings("discovery_evidence", plan.discoveryEvidence);
  out << ",\n";
  strings("semantic_evidence", plan.semanticEvidence);
  out << ",\n";
  strings("host_operations", plan.hostOperations);
  out << ",\n";
  strings("required_includes", plan.requiredIncludes);
  out << ",\n";
  out << "  \"asset_directory\": \"" << Escape(plan.assetDirectory.string())
      << "\",\n  \"assets\": [";
  for (std::size_t index = 0; index < plan.assets.size(); ++index) {
    if (index)
      out << ", ";
    out << "{\"path\": \"" << Escape(plan.assets[index].relativePath.generic_string())
        << "\", \"sha256\": \"" << plan.assets[index].sha256 << "\"}";
  }
  out << "],\n";
  out << "  \"source_exclusions\": [";
  for (std::size_t i = 0; i < plan.sourceExclusions.size(); ++i) {
    if (i)
      out << ", ";
    out << "\"" << Escape(plan.sourceExclusions[i].string()) << "\"";
  }
  out << "],\n  \"required_headers\": [";
  for (std::size_t i = 0; i < plan.headerSha256.size(); ++i) {
    if (i)
      out << ", ";
    out << "{\"path\": \"" << Escape(plan.headerSha256[i].first.string()) << "\", \"sha256\": \""
        << plan.headerSha256[i].second << "\"}";
  }
  out << "],\n  \"callbacks\": [";
  for (std::size_t i = 0; i < plan.callbacks.size(); ++i) {
    if (i)
      out << ", ";
    out << "{\"name\": \"" << plan.callbacks[i].name << "\", \"signature\": \""
        << Escape(plan.callbacks[i].signature) << "\", \"decision\": \""
        << Escape(plan.callbacks[i].decision) << "\"}";
  }
  out << "],\n";
  out << "  \"state\": [";
  for (std::size_t i = 0; i < plan.state.size(); ++i) {
    if (i)
      out << ", ";
    out << "{\"declaration_begin\": " << plan.state[i].identity.declarationRange.begin
        << ", \"declaration_end\": " << plan.state[i].identity.declarationRange.end
        << ", \"name\": \"" << Escape(plan.state[i].identity.name) << "\", \"type\": \""
        << Escape(plan.state[i].identity.spelledType) << "\", \"declaration_source\": \""
        << Escape(plan.state[i].declarationSource) << "\", \"initializer_source\": \""
        << Escape(plan.state[i].initializerSource)
        << "\", \"initializer_begin\": " << plan.state[i].initializerRange.begin
        << ", \"initializer_end\": " << plan.state[i].initializerRange.end << ", \"status\": \""
        << (plan.state[i].identity.status == IdentityStatus::VerifiedPrimitive
                ? "verified_primitive"
            : plan.state[i].identity.status == IdentityStatus::VerifiedValueRecord
                ? "verified_value_record"
            : plan.state[i].identity.status == IdentityStatus::Rejected ? "rejected"
                                                                        : "unresolved")
        << "\", \"record_source\": \"" << Escape(plan.state[i].identity.recordSource.string())
        << "\", \"alias_source\": \"" << Escape(plan.state[i].identity.aliasSource.string())
        << "\", \"reason\": \"" << Escape(plan.state[i].identity.reason) << "\", \"evidence\": [";
    for (std::size_t evidence = 0; evidence < plan.state[i].identity.evidence.size(); ++evidence) {
      if (evidence)
        out << ", ";
      out << "\"" << Escape(plan.state[i].identity.evidence[evidence]) << "\"";
    }
    out << "]}";
  }
  out << "],\n";
  auto statements = [&out](const char* key, const std::vector<PlannedStatement>& items) {
    out << "  \"" << key << "\": [";
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (i)
        out << ", ";
      out << "{\"begin\": " << items[i].range.begin << ", \"end\": " << items[i].range.end
          << ", \"callback\": \"" << items[i].callback << "\", \"source\": \""
          << Escape(items[i].source) << "\"}";
    }
    out << "],\n";
  };
  statements("initialization", plan.initialization);
  statements("update", plan.update);
  statements("drawing", plan.drawing);
  statements("cleanup", plan.cleanup);
  out << "  \"rewrites\": [";
  for (std::size_t i = 0; i < plan.rewrites.size(); ++i) {
    if (i)
      out << ", ";
    out << "{\"begin\": " << plan.rewrites[i].range.begin
        << ", \"end\": " << plan.rewrites[i].range.end
        << ", \"declaration_begin\": " << plan.rewrites[i].declarationBegin << ", \"original\": \""
        << Escape(plan.rewrites[i].original) << "\", \"transformation\": \""
        << Escape(plan.rewrites[i].transformation) << "\", \"evidence\": \""
        << Escape(plan.rewrites[i].evidence) << "\"}";
  }
  out << "]\n}\n";
  return out.str();
}

}  // namespace LevyeCLI
