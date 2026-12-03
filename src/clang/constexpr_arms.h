// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/prune.h"
namespace clang { class CompilerInstance; }
namespace distill {
void analyzeConstexprArms(PruningModel&, clang::CompilerInstance&, const std::vector<EditRange>& macroInvocations);
}
