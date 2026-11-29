// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

#include <optional>

namespace Cli {

struct LinkTarget {
	enum class Kind {
		Resolve,
		PrivatePost,
	};

	Kind kind = Kind::Resolve;
	QString domain;
	uint64 channelId = 0;
	int64 post = 0;
	int64 topic = 0;
	int64 comment = 0;
	bool single = false;
};

[[nodiscard]] std::optional<LinkTarget> ParseDownloadLink(
	const QString &text);

struct PeerTarget {
	QString username;
	uint64 channelId = 0;
};

[[nodiscard]] std::optional<PeerTarget> ParsePeerTarget(
	const QString &text);

} // namespace Cli
