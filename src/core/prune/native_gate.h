// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/prune/extract.h"
namespace distill {
// No process unless a native option is present. Success removes only the native
// pending reasons; all other pruning gates, resolution facts and build argv stay.
// The configuration is the already probed, satisfying flat check compiler.
std::string applyNativeGate(PruningModel&, const Configuration&, const Profile*,
                            const PruneWorkerOptions&);
} // namespace distill
