// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/prune.h"
namespace clang { class CompilerInstance; class Sema; }
namespace distill {
void analyzeUninstantiatedBodies(PruningModel&, clang::CompilerInstance&, const std::vector<EditRange>& macroInvocations);
void analyzeConstrainedConstructors(PruningModel&, clang::CompilerInstance&, clang::Sema&, const std::vector<EditRange>& macroInvocations);
// Policy D3j: user deduction guides that no CTAD attempt can consider.
void analyzeArityDeadGuides(PruningModel&, clang::CompilerInstance&, const std::vector<EditRange>& macroInvocations);
void analyzeConstexprArms(PruningModel&, clang::CompilerInstance&, const std::vector<EditRange>& macroInvocations);
}
