#include "SemanticIdentity.hpp"

#include "SHA256.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <string_view>

namespace LevyeCLI {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

/** @brief Removes a uniquely created private directory and all probe copies. */
struct ProbeDirectory {
  fs::path path;
  ~ProbeDirectory() {
    if (!path.empty()) {
      std::error_code ec;
      fs::remove_all(path, ec);
    }
  }
};

/** @brief Reads a bounded regular file for before/after fingerprint verification. */
bool Read(const fs::path& path, std::string& value) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec) || ec || fs::file_size(path, ec) > 2 * 1024 * 1024 || ec)
    return false;
  std::ifstream input(path, std::ios::binary);
  value.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  return input && !input.bad();
}

/** @brief Restricts generated C++ names to identifiers and scope operators. */
/** @brief Accepts only bounded C++ identifier and scope-token spellings for probes. */
bool Qualified(std::string_view name) {
  if (name.empty() || name.size() > 100 || !std::isalpha(static_cast<unsigned char>(name[0])))
    return false;
  for (std::size_t i = 0; i < name.size(); ++i) {
    const auto ch = static_cast<unsigned char>(name[i]);
    if (std::isalnum(ch) || ch == '_')
      continue;
    if (ch != ':' || i + 1 >= name.size() || name[i + 1] != ':' || i == 0 || i + 2 == name.size())
      return false;
    ++i;
  }
  return true;
}

/** @brief Extracts the element type spelling of a bounded array declaration. */
/** @brief Extracts a bounded array element spelling without evaluating C++ expressions. */
std::string ElementType(std::string type) {
  if (type.starts_with("const "))
    type.erase(0, 6);
  if (type.starts_with("struct "))
    type.erase(0, 7);
  if (type.starts_with("class "))
    type.erase(0, 6);
  const auto bracket = type.find('[');
  if (bracket != std::string::npos)
    type.resize(bracket);
  while (!type.empty() && type.back() == ' ')
    type.pop_back();
  return type;
}

/** @brief Recognizes the explicitly supported built-in value types. */
bool Primitive(std::string_view value) {
  return value == "bool" || value == "char" || value == "signed char" || value == "unsigned char" ||
         value == "short" || value == "unsigned short" || value == "int" || value == "unsigned" ||
         value == "unsigned int" || value == "long" || value == "unsigned long" ||
         value == "long long" || value == "unsigned long long" || value == "float" ||
         value == "double";
}

/** @brief Checks that a compiler-provided integral value is safe to embed in a probe. */
bool IntegralLiteral(std::string_view value) {
  if (value.empty() || value.size() > 32)
    return false;
  if (value.front() == '-')
    value.remove_prefix(1);
  return !value.empty() &&
         std::all_of(value.begin(), value.end(), [](unsigned char ch) { return std::isdigit(ch); });
}

/** @brief Creates a unique private directory; it never reuses an existing path. */
bool CreateProbeDirectory(ProbeDirectory& directory) {
  std::random_device random;
  const auto root = fs::temp_directory_path();
  for (int i = 0; i < 16; ++i) {
    const auto candidate =
        root / ("levye-identity-" + std::to_string(random()) + "-" + std::to_string(random()));
    std::error_code ec;
    if (!fs::create_directory(candidate, ec))
      continue;
    fs::permissions(candidate, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (ec) {
      fs::remove(candidate, ec);
      return false;
    }
    directory.path = candidate;
    return true;
  }
  return false;
}

/** @brief Runs a syntax-only assertion in a disposable copy of the original source. */
bool Probe(const ClangSemanticRequest& request, const fs::path& compiler, ProbeDirectory& directory,
           std::string_view source, std::size_t insertion, std::string_view assertion,
           IdentityResult& result, std::string& diagnostic) {
  if (insertion > source.size() || assertion.size() > 4096 || result.probeCount >= 32) {
    diagnostic = "Invalid probe insertion or count";
    return false;
  }
  if (result.compilerMilliseconds >= 30000) {
    result.error = "Identity probes exceeded total compiler time budget";
    diagnostic = result.error;
    return false;
  }
  std::string copy(source);
  copy.insert(insertion, std::string("\n") + std::string(assertion) + "\n");
  if (copy.size() > 2 * 1024 * 1024 || result.temporaryPeakBytes > 32 * 1024 * 1024 - copy.size()) {
    result.error = "Disposable probe storage limit exceeded";
    diagnostic = result.error;
    return false;
  }
  const auto path = directory.path / ("probe-" + std::to_string(result.probeCount++) + ".cpp");
  ++result.compilerInvocationCount;
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(copy.data(), static_cast<std::streamsize>(copy.size()));
  output.close();
  if (!output) {
    diagnostic = "Cannot write disposable probe";
    return false;
  }
  result.temporaryPeakBytes += copy.size();  // Copies persist until directory cleanup.
  ProcessRequest process;
  process.executable = compiler;
  process.workingDirectory = request.projectRoot;
  process.arguments = {"-std=" + request.cppStandard, "-fsyntax-only", "-fno-color-diagnostics",
                       "-I" + request.source.parent_path().string()};
  for (const auto& include : request.includeDirectories)
    process.arguments.push_back("-I" + include.string());
  process.arguments.push_back(path.string());
  process.environment = {{"PATH", "/usr/bin:/bin"}, {"LANG", "C"}};
#ifdef _WIN32
  process.environment.clear();
  if (const char* systemRoot = std::getenv("SystemRoot"))
    process.environment["SystemRoot"] = systemRoot;
  if (const char* temp = std::getenv("TEMP"))
    process.environment["TEMP"] = temp;
  process.environment["PATH"] = compiler.parent_path().string();
#endif
  process.timeout = std::min({request.timeout, std::chrono::milliseconds(10000),
                              std::chrono::milliseconds(30000 - result.compilerMilliseconds)});
  process.stdoutLimit = 64 * 1024;
  process.stderrLimit = 256 * 1024;
  const auto start = Clock::now();
  const auto executed = RunNativeProcess(process);
  result.compilerMilliseconds +=
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
  diagnostic = executed.standardError;
  if (executed.outcome != ProcessOutcome::Exited) {
    diagnostic = "Probe process failed, timed out or exceeded output: " + executed.error;
    return false;
  }
  return executed.exitCode == 0;
}

/** @brief Obtains Clang's evaluated integral NTTP value from a controlled diagnostic. */
std::optional<std::string> EvaluateIntegral(const ClangSemanticRequest& request,
                                            const fs::path& compiler, ProbeDirectory& directory,
                                            std::string_view source, std::size_t insertion,
                                            std::string_view expression, IdentityResult& result) {
  constexpr std::string_view marker = "LevyeIdentityValueA0753";
  if (source.find(marker) != std::string_view::npos)
    return std::nullopt;
  std::string copy(source);
  const std::size_t bom = copy.starts_with("\xef\xbb\xbf") ? 3 : 0;
  const std::string prelude = "template<auto> struct LevyeIdentityValueA0753;\n";
  copy.insert(bom, prelude);
  const std::string assertion =
      std::string(marker) + "<" + std::string(expression) + "> levye_value_probe;";
  std::string diagnostic;
  if (Probe(request, compiler, directory, copy, insertion + prelude.size(), assertion, result,
            diagnostic))
    return std::nullopt;  // An incomplete template must fail.
  const std::string token = std::string(marker) + "<";
  const auto start = diagnostic.find(token);
  if (start == std::string::npos)
    return std::nullopt;
  const auto valueStart = start + token.size();
  const auto end = diagnostic.find('>', valueStart);
  if (end == std::string::npos || end - valueStart > 32)
    return std::nullopt;
  const std::string value = diagnostic.substr(valueStart, end - valueStart);
  if (value.empty())
    return std::nullopt;
  const auto digits =
      value.front() == '-' ? std::string_view(value).substr(1) : std::string_view(value);
  if (digits.empty() ||
      !std::all_of(digits.begin(), digits.end(), [](unsigned char ch) { return std::isdigit(ch); }))
    return std::nullopt;
  return value;
}

/** @brief Checks whether a direct pre-loop declaration is referenced in the frame. */
bool FrameLive(const SemanticDeclaration& declaration, const SemanticModel& model) {
  if (!declaration.range.valid)
    return false;
  bool direct = false;
  for (const auto& statement : model.initialization)
    if (statement.kind == "DeclStmt" && statement.range.valid &&
        declaration.range.begin >= statement.range.begin &&
        declaration.range.end <= statement.range.end)
      direct = true;
  if (!direct)
    return false;
  for (const auto& reference : model.references) {
    if (reference.declarationId != declaration.id || !reference.range.valid)
      continue;
    for (const auto& statement : model.frame)
      if (statement.range.valid && reference.range.begin >= statement.range.begin &&
          reference.range.end <= statement.range.end)
        return true;
  }
  return false;
}

/** @brief Proves nested plain-value fields through record traits and compiler assertions. */
bool ValidateFields(const SemanticRecord& record, const SemanticModel& model,
                    std::string_view access, std::string& assertions, bool& needsTypeTraits,
                    std::string& reason, unsigned depth = 0) {
  if (depth > 4 || !record.triviallyCopyable || !record.standardLayout) {
    reason = "Nested record exceeds plain-value or depth limits";
    return false;
  }
  for (const auto& [field, type] : record.fields) {
    if (!Qualified(field) || type.find_first_of("*&(") != std::string::npos) {
      reason = "Unsupported owning or callable field: " + field;
      return false;
    }
    const auto element = ElementType(type);
    if (Primitive(element))
      continue;
    std::vector<const SemanticRecord*> matches;
    for (const auto& candidate : model.records)
      if (candidate.filterName == element && candidate.range.valid)
        matches.push_back(&candidate);
    std::string qualified = element;
    if (matches.empty() && element.find(':') == std::string::npos) {
      const auto prefix = record.filterName.rfind(':');
      if (prefix != std::string::npos) {
        qualified = record.filterName.substr(0, prefix + 1) + element;
        for (const auto& candidate : model.records)
          if (candidate.filterName == qualified && candidate.range.valid)
            matches.push_back(&candidate);
      }
    }
    if (!Qualified(qualified) || matches.size() != 1) {
      reason = "Nested field record identity is ambiguous: " + field;
      return false;
    }
    const std::string member = std::string(access) + "." + field;
    const bool array = type.find('[') != std::string::npos;
    needsTypeTraits |= array;
    const std::string tested =
        array ? "typename std::remove_all_extents<decltype(" + member + ")>::type"
              : "decltype(" + member + ")";
    assertions += "static_assert(__is_same(" + tested + ", ::" + qualified + "));\n";
    if (!ValidateFields(*matches.front(), model, member, assertions, needsTypeTraits, reason,
                        depth + 1))
      return false;
  }
  return true;
}
}  // namespace

IdentityResult ResolveSemanticIdentities(const ClangSemanticRequest& request,
                                         const SemanticModel& model) {
  IdentityResult result;
  if (request.cppStandard != "c++17" && request.cppStandard != "c++20" &&
      request.cppStandard != "c++23") {
    result.error = "Unreviewed compiler standard";
    return result;
  }
  if (model.translationUnit != request.source || model.sourceSha256.empty() ||
      !model.mainRange.valid) {
    result.error = "Semantic model provenance does not match the reviewed source";
    return result;
  }
  std::string source;
  if (!Read(request.source, source) || Levye::SHA256(source) != model.sourceSha256) {
    result.error = "Source fingerprint changed before identity resolution";
    return result;
  }
  for (const auto& [path, hash] : model.quotedHeaderSha256) {
    std::string header;
    if (!Read(path, header) || Levye::SHA256(header) != hash) {
      result.error = "Header fingerprint changed before identity resolution: " + path.string();
      return result;
    }
  }
  if (model.initialization.empty() || !model.initialization.back().range.valid) {
    result.error = "No validated insertion boundary before the frame loop";
    return result;
  }
  auto insertion = model.initialization.back().range.end;
  if (model.initialization.back().kind == "CallExpr" ||
      model.initialization.back().kind == "CXXMemberCallExpr") {
    while (insertion < source.size() && std::isspace(static_cast<unsigned char>(source[insertion])))
      ++insertion;
    if (insertion >= source.size() || source[insertion] != ';') {
      result.error = "Cannot prove a complete pre-loop statement boundary";
      return result;
    }
    ++insertion;
  }
  if (insertion > source.size()) {
    result.error = "Probe insertion escapes original source";
    return result;
  }
  auto compiler = request.compiler.empty() ? DiscoverClangExecutable()
                                           : std::optional<fs::path>(request.compiler);
  if (!compiler) {
    result.error = "Clang unavailable";
    return result;
  }
  std::error_code ec;
  *compiler = fs::canonical(*compiler, ec);
  if (ec || !fs::is_regular_file(*compiler, ec) || ec) {
    result.error = "Clang executable unavailable";
    return result;
  }
  if (request.projectRoot.empty() ||
      !compiler->lexically_relative(request.projectRoot.lexically_normal())
           .string()
           .starts_with("..")) {
    result.error = "Project-owned compiler is not trusted";
    return result;
  }
  ProcessRequest version;
  version.executable = *compiler;
  version.workingDirectory = request.projectRoot;
  version.arguments = {"--version"};
  version.timeout = std::chrono::seconds(3);
  version.stdoutLimit = 8192;
  version.stderrLimit = 8192;
  version.environment = {{"PATH", "/usr/bin:/bin"}, {"LANG", "C"}};
#ifdef _WIN32
  version.environment.clear();
  if (const char* systemRoot = std::getenv("SystemRoot"))
    version.environment["SystemRoot"] = systemRoot;
  version.environment["PATH"] = compiler->parent_path().string();
#endif
  const auto identity = RunNativeProcess(version);
  ++result.compilerInvocationCount;
  if (identity.outcome != ProcessOutcome::Exited || identity.exitCode != 0 ||
      identity.standardOutput.find("clang version") == std::string::npos) {
    result.error = "Compiler did not identify as Clang";
    return result;
  }
  const auto numberAt = identity.standardOutput.find_first_of(
      "0123456789", identity.standardOutput.find("clang version") + 13);
  int major = 0;
  if (numberAt == std::string::npos ||
      std::from_chars(identity.standardOutput.data() + numberAt,
                      identity.standardOutput.data() + identity.standardOutput.size(), major)
              .ec != std::errc{} ||
      major < 16 || major > 25) {
    result.error = "Unsupported Clang version";
    return result;
  }
  for (const auto& include : request.includeDirectories) {
    if (!include.is_absolute() || !fs::is_directory(include)) {
      result.error = "Invalid probe include directory";
      return result;
    }
    bool reviewed = !include.lexically_normal()
                         .lexically_relative(request.projectRoot.lexically_normal())
                         .string()
                         .starts_with("..");
    for (const auto& root : request.reviewedExternalIncludeRoots)
      reviewed |= root.is_absolute() && !include.lexically_normal()
                                             .lexically_relative(root.lexically_normal())
                                             .string()
                                             .starts_with("..");
    if (const char* home = std::getenv("HOME"))
      reviewed |= !include.lexically_normal()
                       .lexically_relative(fs::path(home) / ".cache/levye/dependencies/raylib")
                       .string()
                       .starts_with("..");
    if (!reviewed) {
      result.error = "Unreviewed probe include directory";
      return result;
    }
  }
  ProbeDirectory directory;
  if (!CreateProbeDirectory(directory)) {
    result.error = "Cannot create private probe directory";
    return result;
  }
  for (const auto& declaration : model.declarations) {
    if (!FrameLive(declaration, model) || declaration.constexprValue)
      continue;
    StateIdentity state;
    state.declarationId = declaration.id;
    state.name = declaration.name;
    state.spelledType = declaration.type;
    state.typeAliasDeclId = declaration.typeAliasDeclId;
    state.declarationRange = declaration.range;
    if (!Qualified(state.name)) {
      state.status = IdentityStatus::Rejected;
      state.reason = "Unsafe state identifier";
      result.state.push_back(std::move(state));
      continue;
    }
    const auto element = ElementType(declaration.type);
    const auto canonicalElement = ElementType(
        declaration.desugaredType.empty() ? declaration.type : declaration.desugaredType);
    bool resourceAcquisition = false;
    for (const auto& statement : model.initialization)
      if (statement.kind == "DeclStmt" && statement.range.valid &&
          declaration.range.begin >= statement.range.begin &&
          declaration.range.end <= statement.range.end)
        for (const auto& call : statement.calls)
          resourceAcquisition |=
              call.starts_with("Load") || call.starts_with("Create") || call.starts_with("Init");
    if (resourceAcquisition) {
      state.status = IdentityStatus::Rejected;
      state.reason = "Resource acquisition requires ownership and reload review";
    } else if (declaration.type.find_first_of("*&(") != std::string::npos ||
               declaration.desugaredType.find_first_of("*&(") != std::string::npos) {
      state.status = IdentityStatus::Rejected;
      state.reason = "Pointer, reference or callable ownership is unsupported";
    } else if (Primitive(element) &&
               (declaration.desugaredType.empty() || Primitive(canonicalElement))) {
      state.status = IdentityStatus::VerifiedPrimitive;
      state.evidence.push_back(
          "Clang main-invocation declaration type and frame references share declaration ID");
    } else if (Primitive(canonicalElement) && Qualified(element) &&
               !state.typeAliasDeclId.empty()) {
      std::vector<const SemanticAlias*> aliases;
      for (const auto& alias : model.aliases)
        if (alias.filterName == element && alias.range.valid &&
            alias.underlyingType == canonicalElement)
          aliases.push_back(&alias);
      if (aliases.size() != 1) {
        state.status = IdentityStatus::Rejected;
        state.reason = "Primitive alias provenance is ambiguous";
      } else {
        state.aliasSource = aliases.front()->sourceFile;
        const bool array = declaration.type.find('[') != std::string::npos;
        const std::string tested =
            array ? "typename std::remove_all_extents<decltype(" + state.name + ")>::type"
                  : "decltype(" + state.name + ")";
        std::string probeSource = source;
        if (array) {
          const std::size_t bom = probeSource.starts_with("\xef\xbb\xbf") ? 3 : 0;
          probeSource.insert(bom, "#include <type_traits>\n");
        }
        std::string diagnostic;
        const std::string assertion = "static_assert(__is_same(" + tested + ", ::" + element +
                                      ") && "
                                      "__is_same(" +
                                      tested + ", " + canonicalElement + "));";
        if (Probe(request, *compiler, directory, probeSource,
                  insertion + probeSource.size() - source.size(), assertion, result, diagnostic)) {
          state.status = IdentityStatus::VerifiedPrimitive;
          state.evidence.push_back(
              "Compiler proved primitive alias and canonical type in original scope");
        } else {
          state.status = IdentityStatus::Rejected;
          state.reason = "Primitive alias probe failed: " + diagnostic.substr(0, 400);
        }
      }
    } else if (!Qualified(element) || !Qualified(canonicalElement)) {
      state.status = IdentityStatus::Rejected;
      state.reason = "Unresolved or unsupported type spelling";
    } else {
      bool aliasProvenance = true;
      if (!state.typeAliasDeclId.empty()) {
        std::vector<const SemanticAlias*> aliases;
        for (const auto& alias : model.aliases)
          if (alias.filterName == element && alias.range.valid &&
              alias.underlyingType == canonicalElement)
            aliases.push_back(&alias);
        aliasProvenance = aliases.size() == 1;
        if (aliasProvenance)
          state.aliasSource = aliases.front()->sourceFile;
        if (!aliasProvenance) {
          state.status = IdentityStatus::Rejected;
          state.reason = "Alias declaration provenance is missing or ambiguous";
        }
      }
      std::vector<const SemanticRecord*> matches;
      for (const auto& record : model.records)
        if (record.filterName == canonicalElement && record.range.valid)
          matches.push_back(&record);
      if (!aliasProvenance) {
        // Keep the alias rejection rather than inferring identity from its spelling.
      } else if (matches.size() != 1) {
        state.status = IdentityStatus::Rejected;
        state.reason =
            matches.empty() ? "No proven record definition" : "Ambiguous record definitions";
      } else if (!matches.front()->triviallyCopyable || !matches.front()->standardLayout) {
        state.status = IdentityStatus::Rejected;
        state.reason = "Nontrivial or non-standard-layout record";
      } else {
        bool needsTypeTraits = declaration.type.find('[') != std::string::npos;
        std::string fieldAssertions;
        const bool fieldsSafe = ValidateFields(*matches.front(), model, state.name, fieldAssertions,
                                               needsTypeTraits, state.reason);
        if (fieldsSafe) {
          const std::string tested =
              declaration.type.find('[') == std::string::npos
                  ? "decltype(" + state.name + ")"
                  : "typename std::remove_all_extents<decltype(" + state.name + ")>::type";
          const std::string assertion = "static_assert(__is_same(" + tested + ", ::" + element +
                                        ") && "
                                        "__is_same(" +
                                        tested + ", ::" + canonicalElement +
                                        ") && "
                                        "__is_trivially_constructible(" +
                                        tested +
                                        ") && "
                                        "__is_trivially_copyable(" +
                                        tested + ") && __is_standard_layout(" + tested + "));\n" +
                                        fieldAssertions;
          std::string diagnostic;
          std::string probeSource = source;
          if (needsTypeTraits) {
            const std::size_t bom = probeSource.starts_with("\xef\xbb\xbf") ? 3 : 0;
            probeSource.insert(bom, "#include <type_traits>\n");
          }
          const auto probeInsertion = insertion + (probeSource.size() - source.size());
          if (Probe(request, *compiler, directory, probeSource, probeInsertion, assertion, result,
                    diagnostic)) {
            state.status = IdentityStatus::VerifiedValueRecord;
            state.recordSource = matches.front()->sourceFile;
            state.evidence.push_back(
                "Clang __is_same in original lexical scope verified spelled and canonical record "
                "types");
            state.evidence.push_back(
                "Validated record definition range, traits and primitive-only fields");
            if (!state.typeAliasDeclId.empty())
              state.evidence.push_back(
                  "Main AST supplied typeAliasDeclId; alias equality was compiler-probed");
          } else {
            state.status = IdentityStatus::Rejected;
            state.reason = "Compiler type probe failed: " + diagnostic.substr(0, 400);
          }
        } else
          state.status = IdentityStatus::Rejected;
      }
    }
    result.state.push_back(std::move(state));
  }
  std::set<std::string> constantIds;
  for (const auto& reference : model.references) {
    if (reference.targetKind != "VarDecl" || !reference.range.valid ||
        reference.range.macroExpanded || !constantIds.insert(reference.declarationId).second)
      continue;
    const auto local =
        std::find_if(model.declarations.begin(), model.declarations.end(),
                     [&](const auto& item) { return item.id == reference.declarationId; });
    ConstantIdentity constant;
    constant.declarationId = reference.declarationId;
    constant.name = reference.name;
    if (local != model.declarations.end()) {
      if (!local->constexprValue)
        continue;
      constant.sourceFile = request.source;
      constant.declarationRange = local->range;
      constant.value = local->literalValue;
      if (!IntegralLiteral(constant.value)) {
        const auto evaluated = EvaluateIntegral(
            request, *compiler, directory, source, insertion,
            reference.spelling.empty() ? reference.name : reference.spelling, result);
        if (evaluated)
          constant.value = *evaluated;
      }
      if (IntegralLiteral(constant.value)) {
        const std::string assertion =
            "static_assert((" + reference.spelling + ") == (" + constant.value + "));";
        std::string diagnostic;
        constant.verified =
            Probe(request, *compiler, directory, source, insertion, assertion, result, diagnostic);
        if (!constant.verified)
          constant.reason = "Local constant value probe failed: " + diagnostic.substr(0, 400);
        else
          constant.evidence.push_back(
              "Same-invocation constexpr declaration/reference ID and compiler value probe");
      } else
        constant.reason = "Local constexpr value unresolved";
    } else {
      const std::string spelling = reference.spelling.empty() ? reference.name : reference.spelling;
      std::vector<const SemanticConstant*> matches;
      for (const auto& candidate : model.constants)
        if (candidate.filterName == spelling && candidate.range.valid)
          matches.push_back(&candidate);
      if (matches.size() != 1 || !Qualified(spelling))
        constant.reason = "Ambiguous or unresolved external constant declaration/value";
      else {
        constant.sourceFile = matches.front()->sourceFile;
        constant.declarationRange = matches.front()->range;
        constant.value = matches.front()->literalValue;
        if (!IntegralLiteral(constant.value)) {
          const auto evaluated =
              EvaluateIntegral(request, *compiler, directory, source, insertion, spelling, result);
          if (evaluated) {
            constant.value = *evaluated;
            constant.evidence.push_back(
                "Clang evaluated integral NTTP in disposable syntax-only probe");
          }
        }
        if (!IntegralLiteral(constant.value)) {
          constant.reason = "Compiler could not provide a bounded integral constant value";
          result.constants.push_back(std::move(constant));
          continue;
        }
        const std::string assertion = "static_assert(&(" + spelling + ") == &(::" + spelling +
                                      ")); "
                                      "static_assert((" +
                                      spelling + ") == (" + constant.value + "));";
        std::string diagnostic;
        if (Probe(request, *compiler, directory, source, insertion, assertion, result,
                  diagnostic)) {
          constant.verified = true;
          constant.evidence.push_back(
              "Compiler address and evaluated-value assertions in original lexical scope");
          constant.evidence.push_back("Validated, fingerprinted constexpr source range");
        } else
          constant.reason = "Compiler constant probe failed: " + diagnostic.substr(0, 400);
      }
    }
    result.constants.push_back(std::move(constant));
  }
  std::string current;
  if (!Read(request.source, current) || Levye::SHA256(current) != model.sourceSha256) {
    result.error = "Source changed during identity probes";
    return result;
  }
  for (const auto& [path, hash] : model.quotedHeaderSha256)
    if (!Read(path, current) || Levye::SHA256(current) != hash) {
      result.error = "Header changed during identity probes";
      return result;
    }
  return result;
}
}  // namespace LevyeCLI
