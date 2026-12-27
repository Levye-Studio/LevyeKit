#include "MigrationSourceGenerator.hpp"

#include "SHA256.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace LevyeCLI {
namespace {

/** @brief Reads bounded original bytes without following a missing file. */
std::string Read(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream || stream.tellg() < 0 || stream.tellg() > 2 * 1024 * 1024)
    return {};
  stream.seekg(0);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

/** @brief Checks a half-open byte range against the exact source fingerprint. */
bool Valid(const SemanticRange& range, std::string_view source) {
  return range.valid && !range.macroExpanded && range.begin < range.end &&
         range.end <= source.size();
}

/** @brief Retains original statement bytes while qualifying only identity-backed tokens. */
std::string RewriteStatement(const PlannedStatement& statement,
                             const std::vector<PlannedRewrite>& rewrites, std::string_view bytes) {
  std::string text(
      bytes.substr(statement.range.begin, statement.range.end - statement.range.begin));
  for (auto it = rewrites.rbegin(); it != rewrites.rend(); ++it) {
    if (it->transformation != "qualify as GameState member" ||
        it->range.begin < statement.range.begin || it->range.end > statement.range.end)
      continue;
    text.replace(it->range.begin - statement.range.begin, it->range.end - it->range.begin,
                 "s->" + it->original);
  }
  return text;
}

/** @brief Adds a statement terminator only where Clang's extent omitted it. */
void EmitStatement(std::ostringstream& out, std::string text) {
  const auto end = text.find_last_not_of(" \t\r\n");
  if (end == std::string::npos)
    return;
  if (text[end] != ';' && (text[end] != '}' || text.starts_with("s->")))
    text.insert(end + 1, ";");
  out << "  " << text << '\n';
}

/** @brief Locates the declared name without replacing same-spelled type tokens. */
bool SplitDeclaration(const PlannedState& state, std::string& field, std::string& initializer) {
  const auto& source = state.declarationSource;
  const auto& name = state.identity.name;
  const auto found = source.rfind(name);
  if (found == std::string::npos || found == 0 ||
      (found > 0 &&
       (std::isalnum(static_cast<unsigned char>(source[found - 1])) || source[found - 1] == '_')))
    return false;
  auto type = source.substr(0, found);
  const auto typeEnd = type.find_last_not_of(" \t\r\n");
  if (typeEnd == std::string::npos)
    return false;
  type.erase(typeEnd + 1);
  if (type == name)
    type = "::" + type;
  auto tail = source.substr(found + name.size());
  const auto first = tail.find_first_not_of(" \t\r\n");
  tail = first == std::string::npos ? "" : tail.substr(first);
  std::string suffix;
  if (!tail.empty() && tail.front() == '[') {
    const auto close = tail.find_last_of(']');
    if (close == std::string::npos)
      return false;
    suffix = tail.substr(0, close + 1);
    tail = tail.substr(close + 1);
    const auto following = tail.find_first_not_of(" \t\r\n");
    tail = following == std::string::npos ? "" : tail.substr(following);
  }
  if (!suffix.empty() && !tail.empty()) {
    if (tail.front() != '{' || tail.back() != '}' ||
        !std::all_of(tail.begin(), tail.end(), [](unsigned char character) {
          return std::isdigit(character) || std::isspace(character) || character == '{' ||
                 character == '}' || character == ',' || character == '-' || character == '+' ||
                 character == '.' || character == 'f' || character == 'F';
        }))
      return false;
    // Literal-only array initialization can occur in declaration order during construction.
    field = type + " " + name + suffix + tail + ";";
    initializer.clear();
    return true;
  }
  if (!tail.empty() && tail.front() != '=' && tail.front() != '{')
    return false;
  field = type + " " + name + suffix + ";";
  initializer = tail;
  return true;
}

/** @brief Confirms every quoted-header path was among the reviewed source dependencies. */
bool Reviewed(const MigrationPlan& plan, const std::filesystem::path& path) {
  std::error_code error;
  const auto canonical = std::filesystem::weakly_canonical(path, error);
  if (error || std::filesystem::is_symlink(path))
    return false;
  const auto root = std::filesystem::weakly_canonical(plan.projectRoot, error);
  if (error)
    return false;
  if (canonical.native().rfind(root.native() + "/", 0) == 0)
    return true;
  // External framework headers are accepted only if the plan already fingerprinted them.
  return std::any_of(plan.headerSha256.begin(), plan.headerSha256.end(),
                     [&](const auto& item) { return item.first == path; });
}

}  // namespace

MigrationSourceResult GenerateMigrationSource(const MigrationPlan& plan) {
  MigrationSourceResult result;
  auto reject = [&](std::string reason) {
    result.error = std::move(reason);
    return result;
  };
  if (plan.schemaVersion != 1 || plan.readiness != MigrationReadiness::IsolatedGenerationReady ||
      !plan.blockers.empty() || plan.productionEligible || !plan.cleanup.empty())
    return reject("Plan is not eligible for isolated generation");
  if (plan.state.empty() || plan.initialization.empty() || plan.update.empty() ||
      plan.drawing.empty() || plan.callbacks.size() != 10)
    return reject("Required state, lifecycle or callback evidence is missing");
  if (!Reviewed(plan, plan.source))
    return reject("Source path is outside the reviewed project");
  const auto bytes = Read(plan.source);
  if (bytes.empty() || Levye::SHA256(bytes) != plan.sourceSha256)
    return reject("Original source fingerprint changed");
  result.dependencies.push_back(plan.source);
  for (const auto& [header, fingerprint] : plan.headerSha256) {
    if (!Reviewed(plan, header) || Read(header).empty() ||
        Levye::SHA256(Read(header)) != fingerprint)
      return reject("Required header is missing, unsafe or changed: " + header.string());
    result.dependencies.push_back(header);
  }
  if (plan.requiredIncludes.empty())
    return reject("Source include evidence is missing");
  for (const auto& include : plan.requiredIncludes) {
    if (!include.starts_with("#include") || include.find('\n') != std::string::npos ||
        include.find('\r') != std::string::npos || bytes.find(include) == std::string::npos)
      return reject("Source include evidence is inconsistent");
  }
  std::set<std::size_t> declarations;
  for (const auto& state : plan.state) {
    if ((state.identity.status != IdentityStatus::VerifiedPrimitive &&
         state.identity.status != IdentityStatus::VerifiedValueRecord) ||
        state.identity.evidence.empty() || !Valid(state.identity.declarationRange, bytes) ||
        bytes.substr(state.identity.declarationRange.begin,
                     state.identity.declarationRange.end - state.identity.declarationRange.begin) !=
            state.declarationSource)
      return reject("Persistent declaration evidence is invalid: " + state.identity.name);
    declarations.insert(state.identity.declarationRange.begin);
  }
  std::size_t previousEnd = 0;
  for (const auto& rewrite : plan.rewrites) {
    const auto owner = std::find_if(plan.state.begin(), plan.state.end(), [&](const auto& state) {
      return state.identity.declarationId == rewrite.declarationId &&
             state.identity.declarationRange.begin == rewrite.declarationBegin;
    });
    if (rewrite.file != plan.source || !Valid(rewrite.range, bytes) ||
        rewrite.range.begin < previousEnd || !declarations.contains(rewrite.declarationBegin) ||
        owner == plan.state.end() || rewrite.evidence.empty() ||
        bytes.substr(rewrite.range.begin, rewrite.range.end - rewrite.range.begin) !=
            rewrite.original ||
        (rewrite.transformation != "qualify as GameState member" &&
         rewrite.transformation !=
             "extract declaration into GameState and retain ordered initialization"))
      return reject("Rewrite range or identity evidence is invalid");
    previousEnd = rewrite.range.end;
  }
  for (const auto& state : plan.state)
    if (std::none_of(plan.rewrites.begin(), plan.rewrites.end(), [&](const auto& item) {
          return item.transformation ==
                     "extract declaration into GameState and retain ordered initialization" &&
                 item.range.begin == state.identity.declarationRange.begin;
        }))
      return reject("State extraction rewrite is missing");
  auto validateStatements = [&](const std::vector<PlannedStatement>& statements,
                                std::string_view callback) {
    std::size_t prior = 0;
    for (const auto& item : statements) {
      if (item.callback != callback || !Valid(item.range, bytes) || item.range.begin < prior ||
          bytes.substr(item.range.begin, item.range.end - item.range.begin) != item.source)
        return false;
      prior = item.range.end;
    }
    return true;
  };
  if (!validateStatements(plan.initialization, "InitializeState") ||
      !validateStatements(plan.update, "OnUpdate") || !validateStatements(plan.drawing, "OnDraw"))
    return reject("Ordered callback statement evidence is invalid");
  for (const auto& rewrite : plan.rewrites) {
    const auto contained = [&](const auto& statements) {
      return std::count_if(statements.begin(), statements.end(), [&](const auto& statement) {
        return statement.range.begin <= rewrite.range.begin &&
               rewrite.range.end <= statement.range.end;
      });
    };
    const auto count =
        contained(plan.initialization) + contained(plan.update) + contained(plan.drawing);
    if (count != 1 || (rewrite.transformation ==
                           "extract declaration into GameState and retain ordered initialization" &&
                       contained(plan.initialization) != 1))
      return reject("Rewrite is not contained in exactly one planned statement");
  }
  for (const auto& rewrite : plan.rewrites) {
    if (rewrite.range.macroExpanded ||
        (rewrite.range.spellingBegin && !rewrite.range.spellingBegin->file.empty() &&
         rewrite.range.spellingBegin->file != plan.source))
      return reject("Macro or header-originated rewrite is unsupported");
  }
  std::ostringstream out;
  out << "#include <Levye/LevyeKit.hpp>\n#include <new>\n";
  for (const auto& include : plan.requiredIncludes)
    out << include << '\n';
  out << "\nnamespace {\nstruct GameState {\n";
  std::vector<std::string> fields;
  for (const auto& state : plan.state) {
    std::string field, initializer;
    if (!SplitDeclaration(state, field, initializer))
      return reject("Unsupported declaration initializer: " + state.identity.name);
    fields.push_back(field);
    out << "  " << field << '\n';
  }
  out << "};\nGameState* GetState(void* state) { return static_cast<GameState*>(state); }\n";
  out << "void BindServices(const Levye::HostServices* services) { if (services) "
         "Levye::Services::Bind(services); else Levye::Services::Unbind(); }\n";
  out << "void InitializeState(void* state) {\n  new (state) GameState;\n  auto* s = "
         "GetState(state);\n";
  for (const auto& statement : plan.initialization) {
    const auto declared = std::find_if(plan.state.begin(), plan.state.end(), [&](const auto& item) {
      return statement.range.begin <= item.identity.declarationRange.begin &&
             item.identity.declarationRange.end <= statement.range.end;
    });
    if (declared != plan.state.end()) {
      std::string field, initializer;
      if (!SplitDeclaration(*declared, field, initializer))
        return reject("State initialization cannot be represented");
      if (!initializer.empty()) {
        if (initializer.front() == '=')
          EmitStatement(out, "s->" + declared->identity.name + " " + initializer);
        else
          EmitStatement(out, "s->" + declared->identity.name + " = " + initializer);
      }
    } else
      EmitStatement(out, RewriteStatement(statement, plan.rewrites, bytes));
  }
  out << "}\nvoid DestroyState(void* state) { GetState(state)->~GameState(); }\n";
  out << "void OnLoad(void*) {}\nvoid OnBeforeReload(void*) {}\nvoid OnAfterReload(void*) {}\n";
  out << "void OnUpdate(void* state, float deltaTime) {\n  (void)deltaTime;\n  auto* s = "
         "GetState(state);\n";
  for (const auto& statement : plan.update)
    EmitStatement(out, RewriteStatement(statement, plan.rewrites, bytes));
  out << "}\nvoid OnFixedUpdate(void*, float) {}\n";
  out << "void OnDraw(void* state) {\n  auto* s = GetState(state);\n";
  for (const auto& statement : plan.drawing)
    EmitStatement(out, RewriteStatement(statement, plan.rewrites, bytes));
  out << "}\nvoid OnShutdown(void*) {}\n} // namespace\n";
  out << "LEVYE_GAME_EXPORT\nconst Levye::GameAPI* GetGameAPI() {\n";
  out << "  static const Levye::GameAPI api = {.version = Levye::GAME_API_VERSION, .BindServices = "
         "BindServices, .OnLoad = OnLoad, .OnBeforeReload = OnBeforeReload, .OnAfterReload = "
         "OnAfterReload, .OnUpdate = OnUpdate, .OnFixedUpdate = OnFixedUpdate, .OnDraw = OnDraw, "
         ".OnShutdown = OnShutdown, .InitializeState = InitializeState, .DestroyState = "
         "DestroyState, .stateSize = sizeof(GameState)};\n";
  out << "  return &api;\n}\n";
  result.source = out.str();
  result.success = true;
  return result;
}

bool WriteGeneratedMigrationSource(const MigrationSourceResult& result,
                                   const std::filesystem::path& destination, std::string& error) {
  if (!result.success || result.source.empty() || destination.empty() ||
      !std::filesystem::is_directory(destination.parent_path())) {
    error = "No validated source or output directory";
    return false;
  }
#ifdef _WIN32
  HANDLE handle = CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = "Output already exists or cannot be created";
    return false;
  }
  DWORD written = 0;
  const bool okay = result.source.size() <= MAXDWORD &&
                    WriteFile(handle, result.source.data(),
                              static_cast<DWORD>(result.source.size()), &written, nullptr) &&
                    written == result.source.size();
  CloseHandle(handle);
#else
  const int descriptor = open(destination.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (descriptor < 0) {
    error = "Output already exists or cannot be created";
    return false;
  }
  std::size_t written = 0;
  bool okay = true;
  while (written < result.source.size()) {
    const auto count =
        write(descriptor, result.source.data() + written, result.source.size() - written);
    if (count <= 0) {
      okay = false;
      break;
    }
    written += static_cast<std::size_t>(count);
  }
  if (close(descriptor) != 0)
    okay = false;
#endif
  if (!okay) {
    std::error_code ignored;
    std::filesystem::remove(destination, ignored);
    error = "Generated source write failed";
    return false;
  }
  return true;
}

}  // namespace LevyeCLI
