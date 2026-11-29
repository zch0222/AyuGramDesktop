// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_message_source.h"

#include "ayu/cli/cli_main.h"
#include "base/flat_set.h"
#include "data/data_messages.h"
#include "data/data_peer.h"
#include "data/data_search_controller.h"
#include "data/data_session.h"
#include "history/history_item.h"
#include "main/main_session.h"

#include <crl/crl.h>

namespace Cli {
namespace {

constexpr auto kExplicitBatch = 100;

void FillEnumerateFatal(EnumerateResult &result, const RpcFailure &failure) {
	if (failure.cancelled) {
		result.stop = true;
		result.exitCode = Exit::kInterrupted;
		result.error = u"cancelled"_q;
		return;
	}
	if (failure.suspended) {
		result.stop = true;
		result.exitCode = Exit::kRiskStop;
		result.resumeNotBefore = failure.resumeNotBefore;
		result.error = u"rate limit cooldown is active"_q;
		return;
	}
	const auto verdict = ClassifyError(failure.code, failure.type);
	if (verdict.action == ErrorAction::StopCooldown
		|| verdict.action == ErrorAction::StopAuth) {
		result.stop = true;
		result.exitCode = verdict.exitCode;
	}
}

struct PageStats {
	int64 minId = 0;
	QDateTime minDate;
};

[[nodiscard]] PageStats CollectPageStats(
		not_null<Main::Session*> session,
		PeerId peerId,
		const std::vector<MsgId> &ids) {
	auto result = PageStats();
	crl::on_main_sync([&] {
		for (const auto id : ids) {
			if (!result.minId || id.bare < result.minId) {
				result.minId = id.bare;
			}
			const auto item = session->data().message(peerId, id);
			if (!item) {
				continue;
			}
			const auto date = QDateTime::fromSecsSinceEpoch(item->date());
			if (!result.minDate.isValid() || date < result.minDate) {
				result.minDate = date;
			}
		}
	});
	return result;
}

} // namespace

bool EnumerateFilter::passes(
		int64 msgId,
		const QDateTime &date,
		int64 fileSize) const {
	if (fromId > 0 && msgId < fromId) {
		return false;
	}
	if (toId > 0 && msgId > toId) {
		return false;
	}
	if (since.isValid() && date.date() < since) {
		return false;
	}
	if (until.isValid() && date.date() > until) {
		return false;
	}
	if (fileSize > 0) {
		if (minSize > 0 && fileSize < minSize) {
			return false;
		}
		if (maxSize > 0 && fileSize > maxSize) {
			return false;
		}
	}
	return true;
}

Storage::SharedMediaType SharedMediaTypeForKind(MediaKind kind) {
	using Type = Storage::SharedMediaType;
	switch (kind) {
	case MediaKind::Video: return Type::Video;
	case MediaKind::Photo: return Type::Photo;
	case MediaKind::PhotoVideo: return Type::PhotoVideo;
	case MediaKind::Document: return Type::File;
	case MediaKind::Audio: return Type::MusicFile;
	case MediaKind::Voice: return Type::VoiceFile;
	case MediaKind::Round: return Type::RoundFile;
	case MediaKind::Gif: return Type::GIF;
	}
	return Type::kCount;
}

int64 InitialEnumerateOffset(int64 toId) {
	return (toId > 0) ? (toId + 1) : (ServerMaxMsgId.bare - 1);
}

EnumerateResult EnumerateMedia(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const EnumerateOptions &options,
		const Fn<void(std::vector<MediaEntry> &, int64 nextCursor)> &sink) {
	auto result = EnumerateResult();
	const auto useHistory = (options.filter.kind == MediaKind::All);
	const auto type = SharedMediaTypeForKind(options.filter.kind);
	const auto topicRoot = MsgId(options.filter.topicRootId);
	auto offset = options.resumeCursor > 0
		? options.resumeCursor
		: InitialEnumerateOffset(options.filter.toId);
	auto seen = base::flat_set<int64>();
	auto produced = 0;
	while (true) {
		if (options.cancelled && options.cancelled()) {
			result.stop = true;
			result.exitCode = Exit::kInterrupted;
			result.error = u"cancelled"_q;
			result.cursor = offset;
			result.accepted = produced;
			return result;
		}
		if (options.limit > 0 && produced >= options.limit) {
			result.complete = true;
			result.cursor = -1;
			result.accepted = produced;
			return result;
		}
		auto ids = std::vector<MsgId>();
		auto failure = RpcFailure();
		auto failed = false;
		if (useHistory) {
			const auto request = Api::PrepareHistoryRequest(
				peer,
				MsgId(offset),
				Data::LoadDirection::Before);
			failed = !RequestSync(
				session,
				request,
				RequestClass::Page,
				options.governor,
				options.cancelled,
				[&](const Api::HistoryRequestResult &response) {
					const auto parsed = Api::ParseHistoryResult(
						peer,
						MsgId(offset),
						Data::LoadDirection::Before,
						response);
					ids = parsed.messageIds;
				},
				failure);
		} else {
			auto prepared = Api::PrepareSearchRequest(
				peer,
				topicRoot,
				PeerId(0),
				type,
				QString(),
				MsgId(offset),
				Data::LoadDirection::Before);
			if (!prepared) {
				result.error = u"could not prepare the search request"_q;
				result.cursor = offset;
				return result;
			}
			failed = !RequestSync(
				session,
				*prepared,
				RequestClass::Page,
				options.governor,
				options.cancelled,
				[&](const Api::SearchRequestResult &response) {
					const auto parsed = Api::ParseSearchResult(
						peer,
						type,
						MsgId(offset),
						Data::LoadDirection::Before,
						response);
					ids = parsed.messageIds;
				},
				failure);
		}
		if (failed) {
			result.error = u"could not enumerate messages (%1)"_q
				.arg(FailureType(failure));
			FillEnumerateFatal(result, failure);
			result.cursor = offset;
			result.accepted = produced;
			return result;
		}
		if (ids.empty()) {
			result.complete = true;
			result.cursor = -1;
			result.accepted = produced;
			return result;
		}
		const auto stats = CollectPageStats(session, peer->id, ids);
		const auto entries = CollectMediaEntries(session, [&] {
			auto items = std::vector<HistoryItem*>();
			crl::on_main_sync([&] {
				for (const auto id : ids) {
					if (const auto item = session->data().message(
							peer->id,
							id)) {
						items.push_back(item);
					}
				}
			});
			return items;
		}());
		auto accepted = std::vector<MediaEntry>();
		for (auto &entry : entries) {
			const auto bare = entry.msgId.bare;
			if (seen.contains(bare)) {
				continue;
			}
			seen.insert(bare);
			if (!options.filter.passes(bare, entry.date, entry.fileSize)) {
				continue;
			}
			accepted.push_back(std::move(entry));
		}
		if (options.limit > 0
			&& produced + int(accepted.size()) > options.limit) {
			accepted.resize(options.limit - produced);
		}
		produced += int(accepted.size());
		const auto nextCursor = stats.minId;
		if (sink) {
			sink(accepted, nextCursor);
		}
		result.accepted = produced;
		const auto hitFrom = options.filter.fromId > 0
			&& stats.minId <= options.filter.fromId;
		const auto hitSince = options.filter.since.isValid()
			&& stats.minDate.isValid()
			&& stats.minDate.date() < options.filter.since;
		const auto noProgress = stats.minId >= offset;
		if (hitFrom || hitSince || noProgress) {
			result.complete = true;
			result.cursor = -1;
			return result;
		}
		offset = stats.minId;
	}
}

EnumerateResult EnumerateExplicitIds(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const std::vector<MsgId> &ids,
		const EnumerateOptions &options,
		const Fn<void(std::vector<MediaEntry> &)> &sink) {
	auto result = EnumerateResult();
	auto produced = 0;
	for (auto first = ids.begin(); first != ids.end();) {
		if (options.cancelled && options.cancelled()) {
			result.stop = true;
			result.exitCode = Exit::kInterrupted;
			result.error = u"cancelled"_q;
			result.accepted = produced;
			return result;
		}
		const auto left = int(std::distance(first, ids.end()));
		const auto count = std::min(left, kExplicitBatch);
		auto batch = std::vector<MsgId>(first, first + count);
		first += count;
		const auto fetched = FetchMessages(
			session,
			peer,
			batch,
			options.governor,
			options.cancelled);
		if (fetched.failed) {
			result.error = u"could not fetch messages (%1)"_q
				.arg(FailureType(fetched.failure));
			FillEnumerateFatal(result, fetched.failure);
			result.accepted = produced;
			return result;
		}
		auto entries = CollectMediaEntries(session, fetched.items);
		auto accepted = std::vector<MediaEntry>();
		for (auto &entry : entries) {
			if (!options.filter.passes(
					entry.msgId.bare,
					entry.date,
					entry.fileSize)) {
				continue;
			}
			accepted.push_back(std::move(entry));
		}
		if (options.limit > 0
			&& produced + int(accepted.size()) > options.limit) {
			accepted.resize(options.limit - produced);
		}
		produced += int(accepted.size());
		if (sink) {
			sink(accepted);
		}
		result.accepted = produced;
		if (options.limit > 0 && produced >= options.limit) {
			break;
		}
	}
	result.complete = true;
	result.cursor = -1;
	return result;
}

} // namespace Cli
