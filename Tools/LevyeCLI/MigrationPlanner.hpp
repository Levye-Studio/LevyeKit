#pragma once

#include "MigrationPlan.hpp"
#include "ProjectAnalyzer.hpp"

namespace LevyeCLI {

/** @brief Builds a bounded plan from native discovery and verified Clang identities.
 * @param request Reviewed compiler and source inputs used by both semantic passes.
 * @param discovery Static project observations; conversion eligibility is independent.
 * @param semantic Successful native Clang model.
 * @param identity Identity proof produced for the same model.
 * @return A deterministic review plan with explicit blockers on unsafe evidence.
 * @note This function does not execute project CMake, transform source, or authorize production conversion.
 */
[[nodiscard]] MigrationPlan PlanNativeMigration(const ClangSemanticRequest& request,
                                                const Levye::ConversionAnalysis& discovery,
                                                const SemanticModel& semantic,
                                                const IdentityResult& identity);

}  // namespace LevyeCLI
