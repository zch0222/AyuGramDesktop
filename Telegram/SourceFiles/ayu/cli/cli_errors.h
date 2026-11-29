// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

namespace Cli {

enum class ErrorAction {
	FloodWait,
	PremiumFlood,
	TransportRetry,
	FileReference,
	SkipPeer,
	SkipPeerCached,
	SkipItem,
	StopCooldown,
	StopAuth,
	Unknown,
};

struct ErrorVerdict {
	ErrorAction action = ErrorAction::Unknown;
	int seconds = 0;
	int exitCode = 0;
};

[[nodiscard]] ErrorVerdict ClassifyError(int32 code, const QString &type);

} // namespace Cli
