#pragma once

#include "config.hpp"
#include <string>
#include <vector>

namespace ActionDetector {

// Detect runnable project actions/scripts from manifests, lockfiles, and task runners.
// Actions are returned deduplicated and ranked with dev/run servers first.
std::vector<QuickAction> detect(const std::wstring& project_dir);

// Lower rank = higher priority for one-click Play in Working Now and initial drawer selection.
int primary_action_rank(const QuickAction& action);

// Returns the best primary action in list (nullptr if empty).
const QuickAction* primary_action(const std::vector<QuickAction>& list);

} // namespace ActionDetector
