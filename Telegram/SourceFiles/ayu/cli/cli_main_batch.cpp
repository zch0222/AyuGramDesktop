// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_main.h"

#include "ayu/cli/cli_console.h"
#include "ayu/cli/cli_events.h"
#include "ayu/cli/cli_job_runner.h"
#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_message_source.h"
#include "ayu/cli/cli_sync.h"
#include "core/application.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "main/main_account.h"
#include "main/main_app_config.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/download_manager_mtproto.h"
#include "rpl/producer.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <crl/crl_async.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <unordered_set>

namespace Cli {
namespace {

constexpr auto kExplicitRangeLimit = 300;

[[nodiscard]] QString FormatBytes(int64 bytes) {
	const auto mb = double(bytes) / (1024.0 * 1024.0);
	if (mb < 1.0) {
		return QString::number(bytes) + u" B"_q;
	} else if (mb < 1024.0) {
		return QString::number(mb, 'f', 1) + u" MB"_q;
	}
	return QString::number(mb / 1024.0, 'f', 2) + u" GB"_q;
}

[[nodiscard]] QString KindName(MediaKind kind) {
	switch (kind) {
	case MediaKind::Video: return u"video"_q;
	case MediaKind::Photo: return u"photo"_q;
	case MediaKind::PhotoVideo: return u"photo-video"_q;
	case MediaKind::Document: return u"document"_q;
	case MediaKind::Audio: return u"audio"_q;
	case MediaKind::Voice: return u"voice"_q;
	case MediaKind::Round: return u"round"_q;
	case MediaKind::Gif: return u"gif"_q;
	case MediaKind::All: return u"all"_q;
	}
	return u"video"_q;
}

[[nodiscard]] bool KindMatches(MediaKind kind, const MediaEntry &entry) {
	if (kind == MediaKind::All) {
		return true;
	}
	if (entry.photo) {
		return kind == MediaKind::Photo || kind == MediaKind::PhotoVideo;
	}
	const auto document = entry.document;
	if (!document) {
		return false;
	}
	switch (kind) {
	case MediaKind::Video:
		return document->isVideoFile() && !document->isVideoMessage();
	case MediaKind::Photo:
	case MediaKind::PhotoVideo:
		return false;
	case MediaKind::Document:
		return !document->isVideoFile()
			&& !document->isAudioFile()
			&& !document->isVoiceMessage()
			&& !document->isVideoMessage()
			&& !document->isGifv();
	case MediaKind::Audio:
		return document->isAudioFile() && !document->isVoiceMessage();
	case MediaKind::Voice:
		return document->isVoiceMessage();
	case MediaKind::Round:
		return document->isVideoMessage();
	case MediaKind::Gif:
		return document->isGifv();
	case MediaKind::All:
		return true;
	}
	return true;
}

[[nodiscard]] int64 FindResumableJob(
		const JobStore &store,
		JobKind kind,
		uint64 peerId) {
	auto best = int64(0);
	for (const auto &job : store.jobs()) {
		if (job.kind == kind
			&& job.peerId == peerId
			&& job.state != JobState::Done
			&& job.id > best) {
			best = job.id;
		}
	}
	return best;
}

} // namespace

QString SerializeBatchParams(
		const PeerTarget &peer,
		int64 topicRootId,
		const DownloadOptions &download) {
	auto object = QJsonObject();
	object.insert(u"peer_username"_q, peer.username);
	object.insert(u"peer_channel"_q, double(peer.channelId));
	object.insert(u"topic"_q, double(topicRootId));
	object.insert(u"type"_q, KindName(download.mediaKind));
	object.insert(u"from"_q, double(download.fromId));
	object.insert(u"to"_q, double(download.toId));
	object.insert(u"since"_q, download.since.toString(Qt::ISODate));
	object.insert(u"until"_q, download.until.toString(Qt::ISODate));
	object.insert(u"limit"_q, download.limit);
	object.insert(u"min_size"_q, double(download.minSize));
	object.insert(u"max_size"_q, double(download.maxSize));
	object.insert(u"parallel"_q, download.parallel);
	object.insert(u"out"_q, download.outDir);
	object.insert(u"name"_q, download.nameTemplate);
	object.insert(u"write_meta"_q, download.writeMeta);
	return QString::fromUtf8(
		QJsonDocument(object).toJson(QJsonDocument::Compact));
}

bool ParseBatchParams(
		const QString &json,
		PeerTarget &peer,
		int64 &topicRootId,
		DownloadOptions &download) {
	const auto document = QJsonDocument::fromJson(json.toUtf8());
	if (!document.isObject()) {
		return false;
	}
	const auto object = document.object();
	peer = PeerTarget{
		.username = object.value(u"peer_username"_q).toString(),
		.channelId = uint64(object.value(u"peer_channel"_q)
			.toDouble()),
	};
	if (peer.username.isEmpty() && !peer.channelId) {
		return false;
	}
	topicRootId = int64(object.value(u"topic"_q).toDouble());
	const auto kind = MediaKindForName(
		object.value(u"type"_q).toString());
	download.mediaKind = kind ? *kind : MediaKind::Video;
	download.fromId = int64(object.value(u"from"_q).toDouble());
	download.toId = int64(object.value(u"to"_q).toDouble());
	download.since = QDate::fromString(
		object.value(u"since"_q).toString(),
		Qt::ISODate);
	download.until = QDate::fromString(
		object.value(u"until"_q).toString(),
		Qt::ISODate);
	download.limit = object.value(u"limit"_q).toInt();
	download.minSize = int64(object.value(u"min_size"_q).toDouble());
	download.maxSize = int64(object.value(u"max_size"_q).toDouble());
	download.parallel = object.value(u"parallel"_q).toInt(1);
	download.outDir = object.value(u"out"_q).toString();
	download.nameTemplate = object.value(u"name"_q).toString();
	download.writeMeta = object.value(u"write_meta"_q).toBool();
	return true;
}

void Controller::startDownloadChannel() {
	const auto peer = ParsePeerTarget(_options.download.peer);
	if (!peer) {
		PrintErrorLine(u"error: '%1' is not a supported channel target"_q
			.arg(_options.download.peer));
		return finish(Exit::kArgumentError);
	}
	auto download = _options.download;
	startDownloadBatchJob(
		JobKind::Channel,
		*peer,
		0,
		download,
		SerializeBatchParams(*peer, 0, download));
}

void Controller::startDownloadRange() {
	const auto first = ParseDownloadLink(_options.download.links.value(0));
	const auto last = ParseDownloadLink(_options.download.links.value(1));
	if (!first || !last) {
		PrintErrorLine(u"error: both arguments must be post links"_q);
		return finish(Exit::kArgumentError);
	}
	const auto peerOf = [](const LinkTarget &link) {
		return link.channelId
			? u"c%1"_q.arg(link.channelId)
			: (u"@"_q + link.domain);
	};
	if (peerOf(*first) != peerOf(*last)) {
		PrintErrorLine(u"error: both links must point to the same channel"_q);
		return finish(Exit::kArgumentError);
	}
	if (!first->post || !last->post || first->post >= last->post) {
		PrintErrorLine(u"error: the first link must be an older post"_q);
		return finish(Exit::kArgumentError);
	}
	auto peer = PeerTarget();
	if (first->channelId) {
		peer.channelId = first->channelId;
	} else {
		peer.username = first->domain;
	}
	auto download = _options.download;
	download.fromId = first->post;
	download.toId = last->post;
	const auto topic = first->topic;
	startDownloadBatchJob(
		JobKind::Range,
		peer,
		topic,
		download,
		SerializeBatchParams(peer, topic, download));
}

void Controller::startDownloadBatchJob(
		JobKind kind,
		PeerTarget peer,
		int64 topicRootId,
		DownloadOptions download,
		const QString &params,
		int64 jobId) {
	auto &domain = Core::App().domain();
	if (!domain.started()) {
		PrintErrorLine(u"error: local storage is not started"_q);
		return finish(Exit::kInternalError);
	}
	if (!ensureUnlocked()) {
		return;
	}
	auto &account = domain.active();
	if (!account.sessionExists()) {
		PrintErrorLine(u"error: not logged in"_q);
		return finish(Exit::kAuthError);
	}
	const auto jobStore = std::make_shared<JobStore>();
	if (!jobStore->ok()) {
		PrintErrorLine(u"error: could not open the job store"_q);
		return finish(Exit::kInternalError);
	}
	const auto session = &account.session();
	if (session->frozen()) {
		PrintErrorLine(u"error: this account is frozen; downloads stopped"_q);
		return finish(Exit::kRiskStop);
	}
	const auto accountId = session->userId().bare;
	const auto dryRun = _options.dryRun;
	const auto resume = download.resume && !jobId;
	const auto cancelled = [] { return StopRequested(); };
	const auto governor = std::make_shared<RateGovernor>(_options.profile);
	const auto persistedBudget = jobStore->budgetWithin24h(accountId);
	governor->seedBudget(
		persistedBudget.first,
		persistedBudget.second,
		crl::now());
	const auto warnedThrottle = std::make_shared<std::atomic<bool>>(false);
	session->downloader().nonPremiumDelays(
	) | rpl::on_next([=] {
		if (!warnedThrottle->exchange(true)) {
			PrintErrorLine(u"note: non-premium download throttling detected,"
				" falling back to a single file at a time"_q);
		}
		governor->notePremiumFlood();
	}, _lifetime);

	_jobRunning = true;
	crl::async([=] {
		auto errors = std::vector<QString>();
		auto resumeNotBefore = crl::time(0);
		auto stopExit = 0;
		auto resolution = ResolvePeer(session, peer, governor.get(), cancelled);
		if (!resolution.peer) {
			const auto text = DescribeFatal(resolution.failure);
			crl::on_main([=] {
				_jobRunning = false;
				PrintErrorLine(u"error: %1"_q.arg(text));
				if (resolution.failure.suspended) {
					finish(Exit::kRiskStop);
				} else if (resolution.failure.cancelled) {
					finish(Exit::kInterrupted);
				} else {
					finish(Exit::kInternalError);
				}
			});
			return;
		}
		const auto peerId = uint64(resolution.peer->id.value);
		auto effectiveJobId = jobId;
		if (!effectiveJobId && resume) {
			effectiveJobId = FindResumableJob(*jobStore, kind, peerId);
			if (effectiveJobId) {
				PrintErrorLine(u"resuming job %1"_q.arg(effectiveJobId));
			}
		}
		if (!effectiveJobId) {
			effectiveJobId = jobStore->createJob(kind, peerId, params);
			if (!effectiveJobId) {
				crl::on_main([=] {
					_jobRunning = false;
					PrintErrorLine(u"error: could not create a resumable job"_q);
					finish(Exit::kInternalError);
				});
				return;
			}
		}
		const auto job = jobStore->job(effectiveJobId);
		const auto resumeCursor = job ? job->cursorOffsetId : int64(0);
		auto parallel = std::clamp(download.parallel, 1, 3);
		crl::on_main_sync([&] {
			const auto small = session->appConfig().get<int>(
				u"small_queue_max_active_operations_count"_q,
				0);
			const auto large = session->appConfig().get<int>(
				u"large_queue_max_active_operations_count"_q,
				0);
			if (small > 0) {
				parallel = std::min(parallel, small);
			}
			if (large > 0) {
				parallel = std::min(parallel, large);
			}
		});
		parallel = std::max(parallel, 1);

		const auto enumStop = std::make_shared<std::atomic<int>>(0);
		const auto enumResume = std::make_shared<std::atomic<int64>>(0);
		const auto enumError = std::make_shared<std::atomic<int>>(0);
		auto runnerOptions = RunnerOptions{
			.session = session,
			.store = jobStore,
			.governor = governor,
			.jobId = effectiveJobId,
			.accountId = accountId,
			.outDir = download.outDir,
			.nameTemplate = download.nameTemplate,
			.parallel = parallel,
			.writeMeta = download.writeMeta,
			.dryRun = dryRun,
			.cancelled = cancelled,
			.stopHint = [=] { return enumStop->load(); },
			.stopHintResume = [=] { return crl::time(enumResume->load()); },
		};
		const auto filter = EnumerateFilter{
			.kind = download.mediaKind,
			.fromId = download.fromId,
			.toId = download.toId,
			.since = download.since,
			.until = download.until,
			.minSize = download.minSize,
			.maxSize = download.maxSize,
			.topicRootId = topicRootId,
		};
		const auto producer = [&](const Fn<void(QueuedItem)> &feed) {
			auto enumOptions = EnumerateOptions{
				.filter = filter,
				.limit = download.limit,
				.governor = governor.get(),
				.cancelled = cancelled,
				.resumeCursor = resumeCursor > 0 ? resumeCursor : int64(0),
			};
			const auto range = (download.fromId > 0 && download.toId > 0)
				? (download.toId - download.fromId + 1)
				: int64(0);
			const auto kind = download.mediaKind;
			auto fed = std::unordered_set<int64>();
			const auto feedEntries = [&](std::vector<MediaEntry> &entries) {
				auto fresh = std::vector<MediaEntry>();
				for (auto &entry : entries) {
					if (fed.insert(entry.msgId.bare).second) {
						fresh.push_back(std::move(entry));
					}
				}
				RunnerFeedEntries(jobStore, effectiveJobId, fresh, feed);
			};
			// WHY: the cursor advances past a page before its items finish
			// downloading, so an interrupted job has pending rows the resumed
			// enumeration never sees again; re-fetch them by id first.
			auto pending = std::vector<MsgId>();
			for (const auto &item : jobStore->items(effectiveJobId)) {
				const auto retryable = item.state == ItemState::Pending
					|| (item.state == ItemState::Failed && item.attempts < 3);
				if (retryable) {
					pending.push_back(MsgId(item.msgId));
				}
			}
			std::sort(pending.begin(), pending.end());
			pending.erase(std::unique(pending.begin(), pending.end()), pending.end());
			if (!pending.empty()) {
				const auto refetch = EnumerateExplicitIds(
					session,
					resolution.peer,
					pending,
					enumOptions,
					[&](std::vector<MediaEntry> &entries) {
						feedEntries(entries);
					});
				if (!refetch.error.isEmpty()) {
					enumError->store(1);
					enumStop->store(refetch.stop ? refetch.exitCode : 0);
					enumResume->store(int64(refetch.resumeNotBefore));
					return;
				}
			}
			if (resumeCursor < 0) {
				return;
			}
			auto result = EnumerateResult();
			if (range > 0 && range <= kExplicitRangeLimit) {
				auto ids = std::vector<MsgId>();
				ids.reserve(int(range));
				for (auto id = download.fromId; id <= download.toId; ++id) {
					ids.push_back(MsgId(id));
				}
				result = EnumerateExplicitIds(
					session,
					resolution.peer,
					ids,
					enumOptions,
					[&](std::vector<MediaEntry> &entries) {
						auto matching = std::vector<MediaEntry>();
						for (auto &entry : entries) {
							if (KindMatches(kind, entry)) {
								matching.push_back(std::move(entry));
							}
						}
						feedEntries(matching);
					});
			} else {
				result = EnumerateMedia(
					session,
					resolution.peer,
					enumOptions,
					[&](std::vector<MediaEntry> &entries, int64 nextCursor) {
						feedEntries(entries);
						jobStore->setJobCursor(effectiveJobId, nextCursor);
					});
			}
			if (!result.error.isEmpty()) {
				enumError->store(1);
				enumStop->store(result.stop ? result.exitCode : 0);
				enumResume->store(int64(result.resumeNotBefore));
			}
		};
		const auto stats = RunJobRunner(runnerOptions, producer);
		errors = stats.errors;
		stopExit = stats.stopExit;
		resumeNotBefore = stats.resumeNotBefore;
		if (!stopExit && enumStop->load()) {
			stopExit = enumStop->load();
			resumeNotBefore = crl::time(enumResume->load());
		}
		if (enumError->load() && !stopExit) {
			stopExit = Exit::kInternalError;
		}
		if (cancelled() && !stopExit) {
			stopExit = Exit::kInterrupted;
		}
		const auto done = stats.done;
		const auto skipped = stats.skipped;
		const auto failed = stats.failed;
		const auto bytes = stats.bytes;
		crl::on_main([=] {
			_jobRunning = false;
			if (stopExit == Exit::kRiskStop) {
				jobStore->setJobState(
					effectiveJobId,
					JobState::Cooldown,
					resumeNotBefore);
			} else if (stopExit == Exit::kInterrupted) {
				jobStore->setJobState(effectiveJobId, JobState::Running);
			} else if (stopExit || failed) {
				jobStore->setJobState(effectiveJobId, JobState::Failed);
			} else {
				jobStore->setJobState(effectiveJobId, JobState::Done);
			}
			EmitSummaryEvent(effectiveJobId, done, skipped, failed, bytes);
			PrintErrorLine(QString());
			for (const auto &error : errors) {
				PrintErrorLine(u"  failed: "_q + error);
			}
			if (dryRun) {
				PrintLine(u"job %1: planned: %2 (%3)"_q
					.arg(effectiveJobId)
					.arg(done)
					.arg(FormatBytes(bytes)));
			} else {
				PrintLine(u"job %1: done: %2, skipped: %3, failed: %4 (%5)"_q
					.arg(effectiveJobId)
					.arg(done)
					.arg(skipped)
					.arg(failed)
					.arg(FormatBytes(bytes)));
			}
			if (stopExit) {
				return finish(stopExit);
			}
			finish(failed ? Exit::kPartialFailure : Exit::kOk);
		});
	});
}

} // namespace Cli
