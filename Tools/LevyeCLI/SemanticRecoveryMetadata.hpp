#pragma once
#include <filesystem>
#include <functional>
#include <string>
namespace LevyeCLI {
/** @brief Semantic-only identity bound to a verified v2 backup. */
struct SemanticRecoveryIdentity {
  std::string transaction;
  std::filesystem::path root;
  std::string manifestSha256;
  std::string inventorySha256;
  std::string migrationSha256;
  std::string metadataSha256;
};
/** @brief Creates exclusive semantic metadata from an existing v2 manifest.
 * @param backup Explicit backup directory containing manifest.txt and manifest.sha256.
 * @param root Project directory; its canonical path is recorded.
 * @param migrationSha256 Validated migration or generated-output identity digest.
 * @param result Receives verified identity on success.
 * @param error Receives a refusal diagnostic.
 */
[[nodiscard]] bool CreateSemanticRecoveryMetadata(const std::filesystem::path& backup,
                                                  const std::filesystem::path& root,
                                                  const std::string& migrationSha256,
                                                  SemanticRecoveryIdentity& result,
                                                  std::string& error,
                                                  const std::string& ownerTransaction = {});
/** @brief Parses and checks metadata against its backup and expected project root. */
[[nodiscard]] bool ReadSemanticRecoveryMetadata(const std::filesystem::path& backup,
                                                const std::filesystem::path& expectedRoot,
                                                SemanticRecoveryIdentity& result,
                                                std::string& error);
/** @brief Exclusively records publication start or completion for one identity.
 * @note Completion requires a previously verified start marker.
 */
[[nodiscard]] bool WriteSemanticPublicationMarker(const std::filesystem::path& backup,
                                                  const SemanticRecoveryIdentity& identity,
                                                  bool complete, std::string& error,
                                                  const std::function<void()>& afterCreate = {});
/** @brief Validates marker identity and rejects completion without start. */
[[nodiscard]] bool ReadSemanticPublicationMarkers(const std::filesystem::path& backup,
                                                  const SemanticRecoveryIdentity& identity,
                                                  bool& started, bool& completed,
                                                  std::string& error);
/** @brief Reads versioned semantic recovery markers after validating publication eligibility. */
[[nodiscard]] bool ReadSemanticRecoveryMarkers(const std::filesystem::path& backup,
                                               const SemanticRecoveryIdentity& identity,
                                               bool& started, bool& completed, std::string& error);
/** @brief Exclusively creates one recovery marker for an incomplete publication.
 * @note Marker creation does not verify destination restoration.
 */
[[nodiscard]] bool WriteSemanticRecoveryMarker(const std::filesystem::path& backup,
                                               const SemanticRecoveryIdentity& identity,
                                               bool complete, std::string& error,
                                               const std::function<void()>& afterCreate = {});
/** @brief Reads identity-bound completed-publication rollback evidence without mutation. */
[[nodiscard]] bool ReadSemanticRollbackMarkers(const std::filesystem::path& backup,
                                               const SemanticRecoveryIdentity& identity,
                                               bool& started, bool& completed, std::string& error);
/** @brief Exclusively records a semantic rollback phase after validating ownership. */
[[nodiscard]] bool WriteSemanticRollbackMarker(const std::filesystem::path& backup,
                                               const SemanticRecoveryIdentity& identity,
                                               bool complete, std::string& error,
                                               const std::function<void()>& afterCreate = {});
}  // namespace LevyeCLI
