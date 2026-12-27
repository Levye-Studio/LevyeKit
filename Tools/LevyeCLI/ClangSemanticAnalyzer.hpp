#pragma once

#include "NativeProcess.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief One Clang source location with optional file and token extent. */
struct SemanticPoint {
  std::filesystem::path file;
  std::size_t offset = 0;
  std::size_t tokenLength = 0;
  std::size_t line = 0;
  std::size_t column = 0;
};

/** @brief Half-open byte range and macro provenance in an inspected source file. */
struct SemanticRange {
  std::size_t begin = 0;
  std::size_t end = 0;
  bool macroExpanded = false;
  bool valid = false;
  std::optional<SemanticPoint> spellingBegin;
  std::optional<SemanticPoint> spellingEnd;
  std::optional<SemanticPoint> expansionBegin;
  std::optional<SemanticPoint> expansionEnd;
};

/** @brief One source declaration with a Clang ID scoped to this invocation. */
struct SemanticDeclaration {
  std::string id;
  std::string name;
  std::string kind;
  std::string type;
  std::string desugaredType;
  std::string typeAliasDeclId;
  SemanticRange range;
  SemanticRange initializerRange;
  std::string initializerKind;
  bool constexprValue = false;
  std::string literalValue;
  bool plainValueCandidate = false;
};

/** @brief Function body observed in main or a separately filtered user record. */
struct SemanticFunction {
  std::string name;
  std::string kind;
  std::string scopedId;
  std::filesystem::path sourceFile;
  SemanticRange range;
};

/** @brief Source reference to a declaration from the same Clang invocation. */
struct SemanticReference {
  std::string declarationId;
  std::string name;
  std::string targetKind;
  std::string spelling;
  SemanticRange range;
  bool resolved = false;
};

/** @brief Compiler-linked member access and its base declaration in one invocation. */
struct SemanticMemberReference {
  std::string baseDeclarationId;
  std::string memberDeclarationId;
  std::string memberName;
  SemanticRange range;
};

/** @brief Constant observed in a separate filter, without cross-invocation ID claims. */
struct SemanticConstant {
  std::string name;
  std::string filterName;
  std::string scopedId;
  std::string type;
  std::string literalValue;
  std::filesystem::path sourceFile;
  SemanticRange range;
};

/** @brief Record definition observed in a separately filtered invocation.
 * @note Its ID cannot be joined to main-invocation type references by spelling.
 */
struct SemanticRecord {
  std::string name;
  std::string filterName;
  std::string scopedId;
  std::filesystem::path sourceFile;
  SemanticRange range;
  bool triviallyCopyable = false;
  bool standardLayout = false;
  std::vector<std::pair<std::string, std::string>> fields;
};

/** @brief Alias declaration observed without cross-invocation ID equivalence. */
struct SemanticAlias {
  std::string name;
  std::string filterName;
  std::string underlyingType;
  std::filesystem::path sourceFile;
  SemanticRange range;
};

/** @brief Ordered direct statement in the main function or frame loop. */
struct SemanticStatement {
  std::string kind;
  SemanticRange range;
  std::vector<std::string> calls;
};

/** @brief Bounded, normalized observations; never a conversion eligibility decision. */
struct SemanticModel {
  std::filesystem::path translationUnit;
  std::string sourceSha256;
  std::vector<std::pair<std::filesystem::path, std::string>> quotedHeaderSha256;
  std::vector<SemanticDeclaration> declarations;
  std::vector<SemanticFunction> functions;
  std::vector<SemanticReference> references;
  std::vector<SemanticMemberReference> memberReferences;
  std::vector<SemanticConstant> constants;
  std::vector<SemanticRecord> records;
  std::vector<SemanticAlias> aliases;
  std::vector<SemanticStatement> initialization;
  std::vector<SemanticStatement> frame;
  std::vector<SemanticStatement> cleanup;
  std::vector<std::string> calls;
  std::vector<std::string> controlFlow;
  std::vector<std::string> unresolved;
  SemanticRange mainRange;
  std::size_t loopCount = 0;
  std::size_t conditionalCount = 0;
  std::size_t astBytes = 0;
  std::size_t compilerInvocationCount = 0;
  std::size_t retainedAstBytes = 0;
  std::size_t normalizedBytes = 0;
  long long compilerMilliseconds = 0;
  long long parseMilliseconds = 0;
};

/** @brief Explicit compiler and reviewed source inputs for syntax-only inspection. */
struct ClangSemanticRequest {
  std::filesystem::path compiler;
  std::filesystem::path projectRoot;
  std::filesystem::path source;
  std::vector<std::filesystem::path> includeDirectories;
  std::vector<std::filesystem::path> reviewedExternalIncludeRoots;
  std::string cppStandard = "c++20";
  std::size_t maxAstBytes = 8 * 1024 * 1024;
  std::chrono::milliseconds timeout{10000};
};

/** @brief Native semantic backend result; success does not authorize conversion. */
struct ClangSemanticResult {
  bool success = false;
  std::string compilerVersion;
  std::string error;
  std::string diagnostics;
  ProcessOutcome processOutcome = ProcessOutcome::LaunchFailed;
  SemanticModel model;
};

/** @brief Finds a Clang executable only in known installation locations.
 * @return Canonical executable path, or no value when Clang is unavailable.
 */
[[nodiscard]] std::optional<std::filesystem::path> DiscoverClangExecutable();

/** @brief Inspects a reviewed C++ source with one filtered Clang AST invocation.
 * @note Only absolute compiler paths and internally constructed arguments are accepted.
 *       Clang 16–25 is accepted. Output defaults to 8 MiB per invocation and 10 seconds.
 *       Records/constants may be observed in separate filtered invocations, but their
 *       IDs are never joined to main-invocation IDs. This model is not conversion approval.
 *       Windows and Linux behavior has not been validated by the macOS development suite.
 */
[[nodiscard]] ClangSemanticResult AnalyzeWithClang(const ClangSemanticRequest& request);

}  // namespace LevyeCLI
