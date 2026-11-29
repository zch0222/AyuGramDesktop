// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_sync.h"

#include "ayu/cli/cli_main.h"
#include "data/data_channel.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"

#include <mutex>

namespace Cli {
namespace {

constexpr auto kAlbumRadius = 9;

[[nodiscard]] bool ChannelUsable(not_null<ChannelData*> channel) {
	return !channel->isForbidden() || channel->isPublic();
}

std::vector<QString> &NegativeUsernames() {
	static auto result = std::vector<QString>();
	return result;
}

std::mutex &NegativeUsernamesMutex() {
	static auto result = std::mutex();
	return result;
}

[[nodiscard]] bool NegativeUsernameCached(const QString &username) {
	const auto lock = std::lock_guard(NegativeUsernamesMutex());
	return ranges::contains(NegativeUsernames(), username);
}

void NegativeUsernameCacheInsert(const QString &username) {
	const auto lock = std::lock_guard(NegativeUsernamesMutex());
	if (!ranges::contains(NegativeUsernames(), username)) {
		NegativeUsernames().push_back(username);
	}
}

[[nodiscard]] PeerResolution ResolveByUsername(
		not_null<Main::Session*> session,
		const QString &username,
		RateGovernor *governor,
		const Fn<bool()> &cancelled) {
	auto result = PeerResolution();
	crl::on_main_sync([&] {
		result.peer = session->data().peerByUsername(username);
	});
	if (result.peer) {
		return result;
	}
	if (NegativeUsernameCached(username)) {
		result.failure.type = u"USERNAME_NOT_OCCUPIED"_q;
		return result;
	}
	using Flag = MTPcontacts_ResolveUsername::Flag;
	const auto request = MTPcontacts_ResolveUsername(
		MTP_flags(Flag()),
		MTP_string(username),
		MTP_string(QString()));
	result.failed = !RequestSync(
		session,
		request,
		RequestClass::Resolve,
		governor,
		cancelled,
		[&](const MTPcontacts_ResolvedPeer &response) {
			response.match([&](const MTPDcontacts_resolvedPeer &data) {
				session->data().processUsers(data.vusers());
				session->data().processChats(data.vchats());
				if (const auto peerId = peerFromMTP(data.vpeer())) {
					result.peer = session->data().peer(peerId).get();
				}
			});
		},
		result.failure);
	if (result.failed) {
		if (result.failure.type == u"USERNAME_NOT_OCCUPIED"_q
			|| result.failure.type == u"USERNAME_INVALID"_q) {
			NegativeUsernameCacheInsert(username);
		}
		return result;
	}
	return result;
}

[[nodiscard]] PeerResolution ResolveByChannelId(
		not_null<Main::Session*> session,
		uint64 channelId,
		RateGovernor *governor,
		const Fn<bool()> &cancelled) {
	auto result = PeerResolution();
	const auto bare = ChannelId(channelId);
	crl::on_main_sync([&] {
		if (const auto channel = session->data().channelLoaded(bare)) {
			if (ChannelUsable(channel)) {
				result.peer = channel;
			} else {
				result.failure.type = u"CHANNEL_PRIVATE"_q;
			}
		}
	});
	if (!result.failure.type.isEmpty()) {
		return result;
	}
	if (result.peer) {
		return result;
	}
	const auto request = MTPchannels_GetChannels(
		MTP_vector<MTPInputChannel>(
			1,
			MTP_inputChannel(MTP_long(channelId), MTP_long(0))));
	result.failed = !RequestSync(
		session,
		request,
		RequestClass::Resolve,
		governor,
		cancelled,
		[&](const MTPmessages_Chats &response) {
			response.match([&](const auto &data) {
				const auto peer = session->data().processChats(data.vchats());
				if (!peer || peer->id != peerFromChannel(bare)) {
					return;
				}
				if (const auto channel = peer->asChannel()) {
					if (ChannelUsable(channel)) {
						result.peer = channel;
					}
				}
			});
		},
		result.failure);
	if (result.failed) {
		return result;
	}
	return result;
}

struct DiscussionResult {
	PeerData *peer = nullptr;
	RpcFailure failure;
	bool failed = false;
	bool missing = false;
};

[[nodiscard]] DiscussionResult RequestDiscussionPeer(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		MsgId postId,
		RateGovernor *governor,
		const Fn<bool()> &cancelled) {
	auto result = DiscussionResult();
	const auto request = MTPmessages_GetDiscussionMessage(
		peer->input(),
		MTP_int(int32(postId.bare)));
	result.failed = !RequestSync(
		session,
		request,
		RequestClass::Resolve,
		governor,
		cancelled,
		[&](const MTPmessages_DiscussionMessage &response) {
			response.match([&](const MTPDmessages_discussionMessage &data) {
				session->data().processUsers(data.vusers());
				session->data().processChats(data.vchats());
				session->data().processMessages(
					data.vmessages(),
					NewMessageType::Existing);
				if (data.vmessages().v.isEmpty()) {
					result.missing = true;
					return;
				}
				const auto peerId = PeerFromMessage(data.vmessages().v.front());
				if (peerId) {
					result.peer = session->data().peer(peerId).get();
				}
			});
		},
		result.failure);
	if (!result.failed && !result.peer) {
		result.missing = true;
	}
	return result;
}

[[nodiscard]] PeerData *PeerOfItem(not_null<HistoryItem*> item) {
	auto result = (PeerData*)nullptr;
	crl::on_main_sync([&] {
		result = item->history()->peer.get();
	});
	return result;
}

[[nodiscard]] MessageGroupId GroupOfItem(not_null<HistoryItem*> item) {
	auto result = MessageGroupId();
	crl::on_main_sync([&] {
		result = item->groupId();
	});
	return result;
}

[[nodiscard]] MsgId IdOfItem(not_null<HistoryItem*> item) {
	auto result = MsgId();
	crl::on_main_sync([&] {
		result = item->id;
	});
	return result;
}

[[nodiscard]] std::vector<HistoryItem*> AlbumItems(
		not_null<Main::Session*> session,
		not_null<HistoryItem*> item) {
	auto result = std::vector<HistoryItem*>();
	crl::on_main_sync([&] {
		const auto group = session->data().groups().find(item);
		if (!group) {
			return;
		}
		for (const auto &grouped : group->items) {
			result.push_back(grouped.get());
		}
	});
	return result;
}

[[nodiscard]] QString ResolveErrorText(
		const LinkTarget &target,
		const RpcFailure &failure) {
	if (failure.cancelled || failure.suspended) {
		return QString();
	}
	const auto type = FailureType(failure);
	if (target.kind == LinkTarget::Kind::PrivatePost
		&& (type == u"CHANNEL_PRIVATE"_q
			|| type == u"CHANNEL_INVALID"_q
			|| type == u"CHAT_FORBIDDEN"_q)) {
		return u"this private channel is not accessible; join it in Telegram first (%1)"_q
			.arg(type);
	}
	if (type == u"USERNAME_NOT_OCCUPIED"_q
		|| type == u"USERNAME_INVALID"_q) {
		return u"username not found (%1)"_q.arg(type);
	}
	return u"could not resolve the channel (%1)"_q.arg(type);
}

void FillMessageError(
		FetchResult &result,
		const MessagesResult &fetched,
		const QString &what) {
	if (!fetched.failed) {
		return;
	}
	result.error = u"could not fetch %1 (%2)"_q
		.arg(what)
		.arg(FailureType(fetched.failure));
	FillFatal(result, fetched.failure);
}

} // namespace

QString DescribeFatal(const RpcFailure &failure) {
	if (failure.cancelled) {
		return u"cancelled"_q;
	}
	if (failure.suspended) {
		return u"rate limit cooldown is active"_q;
	}
	return FailureType(failure);
}

void FillFatal(FetchResult &result, const RpcFailure &failure) {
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

PeerResolution ResolvePeer(
		not_null<Main::Session*> session,
		const PeerTarget &target,
		RateGovernor *governor,
		const Fn<bool()> &cancelled) {
	return !target.username.isEmpty()
		? ResolveByUsername(session, target.username, governor, cancelled)
		: ResolveByChannelId(session, target.channelId, governor, cancelled);
}

MessagesResult FetchMessages(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const std::vector<MsgId> &ids,
		RateGovernor *governor,
		const Fn<bool()> &cancelled) {
	auto result = MessagesResult();
	if (ids.empty()) {
		return result;
	}
	auto input = QVector<MTPInputMessage>();
	input.reserve(int(ids.size()));
	for (const auto id : ids) {
		input.push_back(MTP_inputMessageID(MTP_int(int32(id.bare))));
	}
	const auto channel = peer->asChannel();
	const auto process = [&](const MTPmessages_Messages &response) {
		session->data().processExistingMessages(channel, response);
	};
	if (channel) {
		const auto request = MTPchannels_GetMessages(
			channel->inputChannel(),
			MTP_vector<MTPInputMessage>(input));
		result.failed = !RequestSync(
			session,
			request,
			RequestClass::Page,
			governor,
			cancelled,
			process,
			result.failure);
	} else {
		const auto request = MTPmessages_GetMessages(
			MTP_vector<MTPInputMessage>(input));
		result.failed = !RequestSync(
			session,
			request,
			RequestClass::Page,
			governor,
			cancelled,
			process,
			result.failure);
	}
	if (result.failed) {
		return result;
	}
	crl::on_main_sync([&] {
		for (const auto id : ids) {
			if (const auto item = session->data().message(peer->id, id)) {
				result.items.push_back(item);
			}
		}
	});
	return result;
}

std::vector<MediaEntry> CollectMediaEntries(
		not_null<Main::Session*> session,
		const std::vector<HistoryItem*> &items) {
	auto result = std::vector<MediaEntry>();
	crl::on_main_sync([&] {
		for (const auto item : items) {
			if (!item) {
				continue;
			}
			const auto media = item->media();
			const auto document = media ? media->document() : nullptr;
			const auto photo = media ? media->photo() : nullptr;
			if (!document && !photo) {
				continue;
			}
			auto entry = MediaEntry();
			entry.fullId = item->fullId();
			entry.peerId = item->fullId().peer;
			entry.msgId = item->id;
			entry.document = document;
			entry.photo = photo;
			entry.groupId = item->groupId().value;
			entry.mediaId = document ? document->id : photo->id;
			entry.mediaKind = document ? u"document"_q : u"photo"_q;
			entry.date = QDateTime::fromSecsSinceEpoch(item->date());
			entry.caption = item->originalText().text;
			entry.views = item->viewsCount();
			if (const auto forwarded = item->Get<HistoryMessageForwarded>()) {
				if (forwarded->originalSender) {
					entry.forwardedFrom = forwarded->originalSender->name();
				} else if (forwarded->originalHiddenSenderInfo) {
					entry.forwardedFrom
						= forwarded->originalHiddenSenderInfo->name;
				}
			}
			entry.fileSize = document
				? document->size
				: photo->imageByteSize(Data::PhotoSize::Large);
			const auto peer = item->history()->peer;
			const auto username = peer->username();
			entry.peerLabel = !username.isEmpty()
				? (u"@"_q + username)
				: peer->isChannel()
				? (u"c"_q + QString::number(peerToChannel(peer->id).bare))
				: (u"peer"_q + QString::number(peer->id.value));
			result.push_back(std::move(entry));
		}
	});
	return result;
}

FetchResult FetchLinkMedia(
		not_null<Main::Session*> session,
		const LinkTarget &target,
		const FetchOptions &options) {
	auto result = FetchResult();
	const auto resolution = (target.kind == LinkTarget::Kind::Resolve)
		? ResolveByUsername(
			session,
			target.domain,
			options.governor,
			options.cancelled)
		: ResolveByChannelId(
			session,
			target.channelId,
			options.governor,
			options.cancelled);
	if (!resolution.peer) {
		result.error = ResolveErrorText(target, resolution.failure);
		FillFatal(result, resolution.failure);
		if (result.error.isEmpty() && !result.stop) {
			result.error = u"could not resolve the channel"_q;
		}
		return result;
	}
	const auto peer = resolution.peer;

	auto item = (HistoryItem*)nullptr;
	if (options.comments && target.comment) {
		const auto discussion = RequestDiscussionPeer(
			session,
			peer,
			MsgId(target.post),
			options.governor,
			options.cancelled);
		if (!discussion.peer) {
			if (!discussion.failed) {
				result.error = u"the linked post has no accessible comments"_q;
			} else if (!discussion.failure.cancelled
				&& !discussion.failure.suspended) {
				result.error = u"could not resolve the comments discussion (%1)"_q
					.arg(FailureType(discussion.failure));
			}
			FillFatal(result, discussion.failure);
			return result;
		}
		const auto fetched = FetchMessages(
			session,
			discussion.peer,
			{ MsgId(target.comment) },
			options.governor,
			options.cancelled);
		if (fetched.failed) {
			FillMessageError(result, fetched, u"the linked comment"_q);
			return result;
		} else if (fetched.items.empty()) {
			result.error = u"could not find the linked comment"_q;
			return result;
		}
		item = fetched.items.front();
	} else {
		const auto fetched = FetchMessages(
			session,
			peer,
			{ MsgId(target.post) },
			options.governor,
			options.cancelled);
		if (fetched.failed) {
			FillMessageError(result, fetched, u"the linked post"_q);
			return result;
		} else if (fetched.items.empty()) {
			result.error = u"could not find the linked post"_q;
			return result;
		}
		item = fetched.items.front();
	}

	auto items = std::vector<HistoryItem*>{ item };
	const auto groupId = GroupOfItem(item);
	if (!options.single && !groupId.empty()) {
		const auto itemPeer = PeerOfItem(item);
		const auto itemId = IdOfItem(item);
		auto ids = std::vector<MsgId>();
		const auto first = std::max(int64(1), itemId.bare - kAlbumRadius);
		for (auto id = first; id <= itemId.bare + kAlbumRadius; ++id) {
			ids.push_back(MsgId(id));
		}
		const auto fetched = FetchMessages(
			session,
			itemPeer,
			ids,
			options.governor,
			options.cancelled);
		if (fetched.failed) {
			FillMessageError(result, fetched, u"the album"_q);
			return result;
		}
		const auto grouped = AlbumItems(session, item);
		if (grouped.size() > 1) {
			items = grouped;
		}
	}
	result.media = CollectMediaEntries(session, items);
	if (result.media.empty()) {
		result.error = u"the linked post has no downloadable media"_q;
	}
	return result;
}

} // namespace Cli
