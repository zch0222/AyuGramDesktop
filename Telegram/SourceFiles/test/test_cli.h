/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

namespace Test {

class Runner;

// The pure-function unit checks for the AyuGram CLI (docs/cli-plan.md §17).
// Every stage is synchronous: the link normalization table, the --type and
// option parsing surface, the name template with its filename cleaning, and
// the Cli::RateGovernor state machine driven by injected clocks. No session,
// account, window, or network is needed, so a scenario may register this
// pack without any of the startup gates.
void AppendCliUnitTests(not_null<Runner*> runner);

} // namespace Test
