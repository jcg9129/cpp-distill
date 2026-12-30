// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/prune.h"
namespace clang { class CompilerInstance; class Sema; }
namespace distill {
void analyzeConstrainedConstructors(PruningModel&, clang::CompilerInstance&, clang::Sema&, const std::vector<EditRange>& macroInvocations);
// D3g/D3i, then D3j: share only immutable system-evaluation membership.
void analyzeConstexprArmsAndGuides(PruningModel&, clang::CompilerInstance&, const std::vector<EditRange>& macroInvocations);
}
