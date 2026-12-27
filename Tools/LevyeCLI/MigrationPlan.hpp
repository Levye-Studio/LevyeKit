#pragma once

#include "ClangSemanticAnalyzer.hpp"
#include "SemanticIdentity.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace LevyeCLI {

/** @brief Evidence-backed readiness of an isolated semantic migration plan. */
enum class MigrationReadiness { Blocked, ReviewOnly, IsolatedGenerationReady };

/** @brief One ordered source statement retained for a future generator. */
struct PlannedStatement {
  std::string callback;
  std::string kind;
  SemanticRange range;
  std::string source;
};

/** @brief One compiler-identified token transformation; no source is changed here. */
struct PlannedRewrite {
  std::filesystem::path file;
  SemanticRange range;
  std::string declarationId;
  std::size_t declarationBegin = 0;
  std::string original;
  std::string transformation;
  std::string evidence;
};

/** @brief A persistent declaration and its exact source initializer, if any. */
struct PlannedState {
  StateIdentity identity;
  SemanticRange initializerRange;
  std::string declarationSource;
  std::string initializerSource;
};

/** @brief One Game API v17 callback and its bounded planning decision. */
struct PlannedCallback {
  std::string name;
  std::string signature;
  std::string decision;
};

/** @brief Project-owned asset selected by static discovery and fingerprinted before packaging.
 * @note The path is relative to MigrationPlan::assetDirectory; the original file is
 * rechecked before any copy is published.
 */
struct PlannedAsset {
  std::filesystem::path relativePath;
  std::string sha256;
};

/** @brief Immutable-input plan for isolated generation, never in-place conversion approval.
 * @note Source and header hashes describe the inspected bytes. Consumers must check
 * them again before using ranges or copying dependencies. A ready plan can still
 * carry compatibility warnings; productionEligible is a separate decision.
 */
struct MigrationPlan {
  int schemaVersion = 1;
  std::filesystem::path projectRoot;
  std::filesystem::path source;
  std::string projectName;
  std::string targetName;
  std::filesystem::path compiler;
  std::string cppStandard;
  std::vector<std::string> discoveryEvidence;
  std::vector<std::string> semanticEvidence;
  std::string originalRaylibVersion;
  std::string inspectedRaylibVersion = "6.2";
  std::string sourceSha256;
  std::vector<std::pair<std::filesystem::path, std::string>> headerSha256;
  std::filesystem::path assetDirectory = "Assets";
  std::vector<PlannedAsset> assets;
  std::vector<std::string> requiredIncludes;
  int windowWidth = 0;
  int windowHeight = 0;
  int targetFps = 0;
  std::string windowTitle;
  std::vector<PlannedState> state;
  std::vector<PlannedCallback> callbacks;
  std::vector<PlannedStatement> initialization;
  std::vector<PlannedStatement> update;
  std::vector<PlannedStatement> drawing;
  std::vector<PlannedStatement> cleanup;
  std::vector<PlannedRewrite> rewrites;
  std::vector<std::string> hostOperations;
  std::vector<std::filesystem::path> sourceExclusions;
  std::vector<std::string> warnings;
  std::vector<std::string> blockers;
  MigrationReadiness readiness = MigrationReadiness::Blocked;
  bool productionEligible = false;
};

/** @brief Serializes the stable plan fields for external review and comparison. */
[[nodiscard]] std::string SerializeMigrationPlanJson(const MigrationPlan& plan);

}  // namespace LevyeCLI
