#pragma once

#include "ClangSemanticAnalyzer.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief Conservative outcome for a declaration's persistent value type. */
enum class IdentityStatus { VerifiedPrimitive, VerifiedValueRecord, Rejected, Unresolved };

/** @brief Evidence for one main-local, frame-live persistent state candidate. */
struct StateIdentity {
  std::string declarationId;
  std::string name;
  std::string spelledType;
  std::string typeAliasDeclId;
  IdentityStatus status = IdentityStatus::Unresolved;
  std::filesystem::path recordSource;
  std::filesystem::path aliasSource;
  SemanticRange declarationRange;
  std::vector<std::string> evidence;
  std::string reason;
};

/** @brief Compiler-checked identity and value of a referenced integral constant. */
struct ConstantIdentity {
  std::string declarationId;
  std::string name;
  std::string value;
  std::filesystem::path sourceFile;
  SemanticRange declarationRange;
  bool verified = false;
  std::vector<std::string> evidence;
  std::string reason;
};

/** @brief Identity decisions and diagnostics for a single inspected translation unit. */
struct IdentityResult {
  std::vector<StateIdentity> state;
  std::vector<ConstantIdentity> constants;
  std::vector<std::string> unresolved;
  std::size_t probeCount = 0;
  std::size_t compilerInvocationCount = 0;
  long long compilerMilliseconds = 0;
  std::size_t temporaryPeakBytes = 0;
  std::string error;
};

/** @brief Proves bounded state and constant relationships with syntax-only probes.
 * @param request The same reviewed compiler and source inputs used for the semantic model.
 * @param model A successful native model with original source/header fingerprints.
 * @return Compiler-backed identities or explicit rejection; never conversion approval.
 * @note Probes use disposable source copies and never execute a generated program.
 */
[[nodiscard]] IdentityResult ResolveSemanticIdentities(const ClangSemanticRequest& request,
                                                       const SemanticModel& model);

}  // namespace LevyeCLI
