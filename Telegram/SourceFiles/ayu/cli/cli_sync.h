// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_errors.h"
#include "ayu/cli/cli_events.h"
#include "ayu/cli/cli_link.h"
#include "ayu/cli/cli_rate_governor.h"
#include "ayu/utils/telegram_helpers.h"
#include "apiwrap.h"
#include "base/basic_types.h"
#include "data/data_msg_id.h"
#include "data/data_peer_id.h"
#include "main/main_session.h"
#include "mtproto/mtproto_response.h"

#include <QtCore/QDateTime>
#include <crl/crl.h>
#include <crl/crl_time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

class DocumentData;
class HistoryItem;
class PeerData;
class PhotoData;

namespace Cli {

struct MediaEntry {
	FullMsgId fullId;
	PeerId peerId;
	MsgId msgId;
	QString peerLabel;
	DocumentData *document = nullptr;
	PhotoData *photo = nullptr;
	uint64 groupId = 0;
	uint64 mediaId = 0;
	int64 fileSize = 0;
	QString mediaKind;
	QDateTime date;
	QString caption;
	int views = -1;
	QString forwardedFrom;

	[[nodiscard]] bool empty() const {
		return !document && !photo;
	}
};

struct FetchOptions {
	bool single = false;
	bool comments = false;
	RateGovernor *governor = nullptr;
	Fn<bool()> cancelled;
};

struct FetchResult {
	QString error;
	std::vector<MediaEntry> media;
	bool stop = false;
	int exitCode = 0;
	crl::time resumeNotBefore = 0;
};

struct RpcFailure {
	bool cancelled = false;
	bool timeout = false;
	bool suspended = false;
	int32 code = 0;
	QString type;
	QString description;
	crl::time resumeNotBefore = 0;
};

[[nodiscard]] inline bool HasFailure(const RpcFailure &failure) {
	return failure.cancelled
		|| failure.timeout
		|| failure.suspended
		|| failure.code
		|| !failure.type.isEmpty();
}

[[nodiscard]] inline QString FailureType(const RpcFailure &failure) {
	if (failure.timeout) {
		return u"request timeout"_q;
	}
	return failure.type.isEmpty() ? u"unknown error"_q : failure.type;
}

namespace details {

constexpr auto kRequestTimeout = std::chrono::seconds(90);
constexpr auto kWaitStep = std::chrono::milliseconds(100);

template <typename Result>
struct RpcState {
	TimedCountDownLatch done{ 1 };
	std::atomic<bool> abandoned{ false };
	std::atomic<mtpRequestId> requestId{ 0 };
	bool success = false;
	int32 code = 0;
	QString type;
	QString description;
};

[[nodiscard]] inline bool SleepCancellable(
		crl::time delay,
		const Fn<bool()> &cancelled) {
	auto remaining = delay;
	while (remaining > 0) {
		if (cancelled && cancelled()) {
			return false;
		}
		const auto step = std::min(remaining, crl::time(100));
		std::this_thread::sleep_for(std::chrono::milliseconds(step));
		remaining -= step;
	}
	return true;
}

template <typename Request>
void CancelRpc(
		not_null<Main::Session*> session,
		const std::shared_ptr<RpcState<typename Request::ResponseType>> &state) {
	state->abandoned = true;
	const auto id = state->requestId.exchange(0);
	if (id) {
		crl::on_main([=] {
			session->api().request(id).cancel();
		});
	}
}

} // namespace details

// WHY: the one bridge between orchestration worker threads and the main
// thread network stack; every CLI request goes through it so governor
// pacing, flood waits, cancellation and NDJSON flood events stay uniform.
// The apply callback runs on the main thread inside the done handler.
template <typename Request>
[[nodiscard]] bool RequestSync(
		not_null<Main::Session*> session,
		const Request &request,
		RequestClass cls,
		RateGovernor *governor,
		const Fn<bool()> &cancelled,
		const Fn<void(const typename Request::ResponseType &)> &apply,
		RpcFailure &failure) {
	using Result = typename Request::ResponseType;
	using details::RpcState;
	while (true) {
		if (cancelled && cancelled()) {
			failure = { .cancelled = true };
			return false;
		}
		if (governor) {
			const auto plan = governor->acquire(cls, cancelled);
			if (plan.suspended) {
				failure = {
					.suspended = true,
					.resumeNotBefore = plan.resumeNotBefore,
				};
				return false;
			}
		}
		failure = {};
		const auto state = std::make_shared<RpcState<Result>>();
		const auto sharedRequest = std::make_shared<Request>(request);
		crl::on_main([=] {
			if (state->abandoned) {
				return;
			}
			const auto id = session->api().request(std::move(*sharedRequest))
			.done([=](const Result &result) {
				if (!state->abandoned) {
					if (apply) {
						apply(result);
					}
					state->success = true;
				}
				state->done.countDown();
			}).fail([=](const MTP::Error &error) {
				if (!state->abandoned) {
					state->code = error.code();
					state->type = error.type();
					state->description = error.description();
				}
				state->done.countDown();
			}).handleFloodErrors().send();
			state->requestId = id;
		});

		const auto started = std::chrono::steady_clock::now();
		while (true) {
			if (state->done.await(details::kWaitStep)) {
				break;
			}
			if (cancelled && cancelled()) {
				details::CancelRpc<Request>(session, state);
				failure = { .cancelled = true };
				return false;
			}
			if (std::chrono::steady_clock::now() - started
				> details::kRequestTimeout) {
				details::CancelRpc<Request>(session, state);
				failure = { .timeout = true };
				return false;
			}
		}
		if (state->success) {
			if (governor) {
				governor->onSuccess(cls);
			}
			return true;
		}

		failure.code = state->code;
		failure.type = state->type;
		failure.description = state->description;
		const auto verdict = ClassifyError(failure.code, failure.type);
		if (verdict.action != ErrorAction::FloodWait
			&& verdict.action != ErrorAction::PremiumFlood) {
			if (governor) {
				if (verdict.action == ErrorAction::Unknown) {
					governor->noteUnclassifiedError();
				} else {
					governor->noteClassifiedError();
				}
			}
			return false;
		}
		if (!governor) {
			return false;
		}
		EmitFloodEvent(cls, verdict.seconds);
		const auto plan = governor->onFlood(cls, verdict.seconds);
		if (plan.suspend) {
			failure.suspended = true;
			failure.resumeNotBefore = plan.resumeNotBefore;
			return false;
		}
		if (!details::SleepCancellable(plan.wait, cancelled)) {
			failure = { .cancelled = true };
			return false;
		}
	}
}

struct PeerResolution {
	PeerData *peer = nullptr;
	RpcFailure failure;
	bool failed = false;
};

[[nodiscard]] PeerResolution ResolvePeer(
	not_null<Main::Session*> session,
	const PeerTarget &target,
	RateGovernor *governor,
	const Fn<bool()> &cancelled);

struct MessagesResult {
	std::vector<HistoryItem*> items;
	RpcFailure failure;
	bool failed = false;
};

[[nodiscard]] MessagesResult FetchMessages(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	const std::vector<MsgId> &ids,
	RateGovernor *governor,
	const Fn<bool()> &cancelled);

[[nodiscard]] std::vector<MediaEntry> CollectMediaEntries(
	not_null<Main::Session*> session,
	const std::vector<HistoryItem*> &items);

[[nodiscard]] QString DescribeFatal(const RpcFailure &failure);
void FillFatal(FetchResult &result, const RpcFailure &failure);

[[nodiscard]] FetchResult FetchLinkMedia(
	not_null<Main::Session*> session,
	const LinkTarget &target,
	const FetchOptions &options);

} // namespace Cli
