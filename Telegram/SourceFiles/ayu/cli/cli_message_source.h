// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_options.h"
#include "ayu/cli/cli_sync.h"
#include "base/basic_types.h"
#include "storage/storage_shared_media.h"

#include <QtCore/QDate>
#include <QtCore/QDateTime>

namespace Cli {

struct EnumerateFilter {
	MediaKind kind = MediaKind::Video;
	int64 fromId = 0;
	int64 toId = 0;
	QDate since;
	QDate until;
	int64 minSize = 0;
	int64 maxSize = 0;
	int64 topicRootId = 0;

	[[nodiscard]] bool passes(
		int64 msgId,
		const QDateTime &date,
		int64 fileSize) const;
};

struct EnumerateOptions {
	EnumerateFilter filter;
	int limit = 0;
	RateGovernor *governor = nullptr;
	Fn<bool()> cancelled;
	int64 resumeCursor = 0;
};

struct EnumerateResult {
	QString error;
	bool stop = false;
	int exitCode = 0;
	crl::time resumeNotBefore = 0;
	bool complete = false;
	int64 cursor = 0;
	int accepted = 0;
};

[[nodiscard]] Storage::SharedMediaType SharedMediaTypeForKind(MediaKind kind);

[[nodiscard]] int64 InitialEnumerateOffset(int64 toId);

// WHY: the cursor handed to the sink after every page is the offset the
// next page would start from; persisting it after the page's items makes
// an interrupted enumeration resumable without re-scanning finished pages.
[[nodiscard]] EnumerateResult EnumerateMedia(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	const EnumerateOptions &options,
	const Fn<void(std::vector<MediaEntry> &, int64 nextCursor)> &sink);

[[nodiscard]] EnumerateResult EnumerateExplicitIds(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	const std::vector<MsgId> &ids,
	const EnumerateOptions &options,
	const Fn<void(std::vector<MediaEntry> &)> &sink);

} // namespace Cli
