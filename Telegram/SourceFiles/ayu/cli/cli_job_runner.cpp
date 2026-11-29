// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_job_runner.h"

#include "ayu/cli/cli_console.h"
#include "ayu/cli/cli_downloader.h"
#include "ayu/cli/cli_events.h"
#include "ayu/cli/cli_main.h"
#include "ayu/features/forward/ayu_sync.h"
#include "ayu/utils/telegram_helpers.h"
#include "main/main_session.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <crl/crl.h>
#include <crl/crl_async.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>

namespace Cli {
namespace {

constexpr auto kMaxErrors = 100;
constexpr auto kStallCooldown = crl::time(60000);

struct SharedState {
	const RunnerOptions *options = nullptr;

	std::mutex queueMutex;
	std::condition_variable queueCv;
	std::deque<QueuedItem> queue;
	bool closed = false;

	std::atomic<int> stopExit{ 0 };
	std::atomic<int64> resumeNotBefore{ 0 };

	std::atomic<int> done{ 0 };
	std::atomic<int> skipped{ 0 };
	std::atomic<int> failed{ 0 };
	std::atomic<int64> bytes{ 0 };

	std::mutex errorsMutex;
	std::vector<QString> errors;
	int suppressedErrors = 0;

	std::mutex dupMutex;
	std::condition_variable dupCv;
	std::map<uint64, QString> mediaPaths;

	std::mutex activeMutex;
	std::condition_variable activeCv;
	int activeDownloads = 0;

	std::mutex metaMutex;
	std::unique_ptr<QFile> metaFile;
	bool metaFailed = false;
	QString outDir;
};

void PushItem(SharedState &state, QueuedItem item) {
	{
		const auto lock = std::lock_guard(state.queueMutex);
		state.queue.push_back(std::move(item));
	}
	state.queueCv.notify_one();
}

void CloseQueue(SharedState &state) {
	{
		const auto lock = std::lock_guard(state.queueMutex);
		state.closed = true;
	}
	state.queueCv.notify_all();
}

[[nodiscard]] std::optional<QueuedItem> PopItem(SharedState &state) {
	auto lock = std::unique_lock(state.queueMutex);
	state.queueCv.wait(lock, [&] {
		return !state.queue.empty() || state.closed;
	});
	if (state.queue.empty()) {
		return std::nullopt;
	}
	auto result = std::move(state.queue.front());
	state.queue.pop_front();
	return result;
}

void SetStop(SharedState &state, int code, crl::time resumeNotBefore = 0) {
	auto expected = 0;
	if (state.stopExit.compare_exchange_strong(expected, code)
		&& resumeNotBefore > 0) {
		state.resumeNotBefore.store(int64(resumeNotBefore));
	}
}

void AddError(SharedState &state, const QString &text) {
	const auto lock = std::lock_guard(state.errorsMutex);
	if (state.errors.size() < kMaxErrors) {
		state.errors.push_back(text);
	} else {
		++state.suppressedErrors;
	}
}

[[nodiscard]] bool FileComplete(const QString &path, int64 expectedSize) {
	const auto info = QFileInfo(path);
	return !path.isEmpty()
		&& info.isFile()
		&& (expectedSize <= 0
			? info.size() > 0
			: info.size() == expectedSize);
}

[[nodiscard]] QString FormatBytes(int64 bytes) {
	const auto mb = double(bytes) / (1024.0 * 1024.0);
	if (mb < 1.0) {
		return QString::number(bytes) + u" B"_q;
	} else if (mb < 1024.0) {
		return QString::number(mb, 'f', 1) + u" MB"_q;
	}
	return QString::number(mb / 1024.0, 'f', 2) + u" GB"_q;
}

void WriteMetaLine(
		SharedState &state,
		const MediaEntry &media,
		const QString &path) {
	const auto &options = *state.options;
	if (!options.writeMeta || options.dryRun) {
		return;
	}
	const auto lock = std::lock_guard(state.metaMutex);
	if (state.metaFailed) {
		return;
	}
	if (!state.metaFile) {
		if (state.outDir.isEmpty() || !QDir().mkpath(state.outDir)) {
			state.metaFailed = true;
			return;
		}
		const auto filePath = QDir(state.outDir).filePath(u"meta.ndjson"_q);
		auto file = std::make_unique<QFile>(filePath);
		if (!file->open(QIODevice::WriteOnly | QIODevice::Append)) {
			state.metaFailed = true;
			return;
		}
		state.metaFile = std::move(file);
	}
	auto object = QJsonObject();
	object.insert(u"peer"_q, media.peerLabel);
	object.insert(u"msg_id"_q, double(media.msgId.bare));
	object.insert(u"date"_q, media.date.toString(Qt::ISODate));
	if (!media.caption.isEmpty()) {
		object.insert(u"caption"_q, media.caption);
	}
	if (media.views >= 0) {
		object.insert(u"views"_q, media.views);
	}
	if (!media.forwardedFrom.isEmpty()) {
		object.insert(u"forwarded_from"_q, media.forwardedFrom);
	}
	object.insert(u"file"_q, path);
	if (media.fileSize > 0) {
		object.insert(u"size"_q, double(media.fileSize));
	}
	const auto line = QJsonDocument(object).toJson(QJsonDocument::Compact);
	state.metaFile->write(line.constData(), line.size());
	state.metaFile->write("\n", 1);
	state.metaFile->flush();
}

void EmitItem(
		const RunnerOptions &options,
		const MediaEntry &media,
		const QString &state,
		const QString &path,
		int64 bytes) {
	EmitItemEvent(
		options.jobId,
		media.peerLabel,
		media.msgId.bare,
		state,
		path,
		bytes);
}

void CompleteDup(
		SharedState &state,
		uint64 mediaId,
		const QString &path) {
	{
		const auto lock = std::lock_guard(state.dupMutex);
		state.mediaPaths[mediaId] = path;
	}
	state.dupCv.notify_all();
}

void ReleaseDup(SharedState &state, uint64 mediaId) {
	{
		const auto lock = std::lock_guard(state.dupMutex);
		state.mediaPaths.erase(mediaId);
	}
	state.dupCv.notify_all();
}

void ProcessItem(SharedState &state, const QueuedItem &item) {
	const auto &options = *state.options;
	const auto &media = item.media;
	const auto peerId = uint64(media.peerId.value);
	const auto msgId = media.msgId.bare;
	const auto mediaId = int64(media.mediaId);
	const auto setState = [&](ItemState itemState,
			const QString &path = QString(),
			const QString &error = QString()) {
		options.store->setItemState(
			item.rowJobId,
			peerId,
			msgId,
			mediaId,
			itemState,
			path,
			error);
	};
	if (item.state == ItemState::Done
		&& FileComplete(item.storedPath, media.fileSize)) {
		CompleteDup(state, media.mediaId, item.storedPath);
		++state.skipped;
		EmitItem(options, media, u"skipped"_q, item.storedPath, 0);
		return;
	}
	if (item.state == ItemState::Failed && item.attempts >= 3) {
		++state.failed;
		AddError(state, u"message %1 permanently failed after 3 attempts"_q
			.arg(msgId));
		EmitItem(options, media, u"failed"_q, QString(), 0);
		return;
	}
	if (options.dryRun) {
		++state.done;
		state.bytes += std::max(media.fileSize, int64(0));
		return;
	}
	if (options.stopHint) {
		if (const auto hint = options.stopHint()) {
			SetStop(state, hint, options.stopHintResume
				? options.stopHintResume()
				: 0);
			return;
		}
	}
	if (options.governor->budgetExceeded(crl::now())) {
		SetStop(state, Exit::kRiskStop);
		AddError(state, u"the configured daily budget is exhausted"_q);
		return;
	}
	{
		auto lock = std::unique_lock(state.dupMutex);
		while (true) {
			const auto it = state.mediaPaths.find(media.mediaId);
			if (it == state.mediaPaths.end()) {
				state.mediaPaths.emplace(media.mediaId, QString());
				break;
			}
			if (!it->second.isEmpty()) {
				const auto duplicatePath = it->second;
				lock.unlock();
				setState(ItemState::Skipped, duplicatePath);
				++state.skipped;
				EmitItem(options, media, u"skipped"_q, duplicatePath, 0);
				return;
			}
			state.dupCv.wait(lock);
		}
	}
	if (state.stopExit.load() != 0) {
		ReleaseDup(state, media.mediaId);
		return;
	}
	if (options.governor->forceSingleFile()) {
		auto lock = std::unique_lock(state.activeMutex);
		state.activeCv.wait(lock, [&] {
			return state.activeDownloads == 0 || state.stopExit.load() != 0;
		});
	}
	{
		const auto lock = std::lock_guard(state.activeMutex);
		++state.activeDownloads;
	}
	const auto finishActive = gsl::finally([&] {
		{
			const auto lock = std::lock_guard(state.activeMutex);
			--state.activeDownloads;
		}
		state.activeCv.notify_all();
	});

	const auto lastPrint = std::make_shared<std::atomic<int64>>(0);
	const auto jobId = options.jobId;
	const auto parallel = options.parallel;
	const auto progress = [=](int64 offset, int64 total) {
		const auto now = crl::now();
		if (now - lastPrint->load() < 500 && offset < total) {
			return;
		}
		lastPrint->store(now);
		if (JsonEventsEnabled()) {
			EmitProgressEvent(jobId, msgId, offset, total);
		} else if (parallel == 1) {
			PrintError(u"\r%1 / %2   "_q.arg(
				FormatBytes(offset),
				FormatBytes(total)));
		}
	};

	auto info = DownloadInfo();
	auto stopForStalls = false;
	for (auto attempt = 0; attempt != 2; ++attempt) {
		info = DownloadMedia({
			.session = options.session,
			.media = media,
			.outDir = options.outDir,
			.nameTemplate = options.nameTemplate,
			.reusePath = item.storedPath,
			.governor = options.governor.get(),
			.cancelled = options.cancelled,
			.progress = progress,
		});
		if (!info.stalled) {
			break;
		}
		if (options.governor->noteFileStalled() == StallVerdict::StopJob) {
			stopForStalls = true;
			break;
		}
		if (attempt == 1) {
			break;
		}
		AddError(state, u"message %1 stalled, cooling down before one retry"_q
			.arg(msgId));
		if (!details::SleepCancellable(kStallCooldown, options.cancelled)) {
			info = DownloadInfo();
			info.cancelled = true;
			info.error = u"cancelled"_q;
			break;
		}
	}
	if (info.stalled) {
		setState(ItemState::Failed, QString(), info.error);
		++state.failed;
		AddError(state, stopForStalls
			? u"message %1 stalled repeatedly, job stopped"_q.arg(msgId)
			: u"message %1 stalled"_q.arg(msgId));
		if (stopForStalls) {
			SetStop(state, Exit::kPartialFailure);
		}
		EmitItem(options, media, u"failed"_q, QString(), 0);
		ReleaseDup(state, media.mediaId);
		return;
	}
	if (info.suspended) {
		setState(ItemState::Pending, info.path);
		SetStop(state, Exit::kRiskStop, info.resumeNotBefore);
		AddError(state, info.error);
		ReleaseDup(state, media.mediaId);
		return;
	}
	if (info.cancelled) {
		setState(ItemState::Pending, info.path);
		SetStop(state, Exit::kInterrupted);
		ReleaseDup(state, media.mediaId);
		return;
	}
	if (!info.ok) {
		setState(ItemState::Failed, info.path, info.error);
		++state.failed;
		AddError(state, u"message %1: %2"_q.arg(msgId).arg(info.error));
		EmitItem(options, media, u"failed"_q, QString(), 0);
		if (options.governor->unclassifiedStreak() >= 10) {
			AddError(state, u"too many unclassified errors, stopping"_q);
			SetStop(state, Exit::kPartialFailure);
		}
		ReleaseDup(state, media.mediaId);
		return;
	}
	CompleteDup(state, media.mediaId, info.path);
	const auto size = std::max(
		media.fileSize,
		QFileInfo(info.path).size());
	if (info.skipped) {
		setState(ItemState::Skipped, info.path);
		++state.skipped;
		EmitItem(options, media, u"skipped"_q, info.path, 0);
	} else {
		setState(ItemState::Done, info.path);
		++state.done;
		state.bytes += size;
		options.store->recordBudget(options.accountId, 1, size);
		EmitItem(options, media, u"done"_q, info.path, size);
		WriteMetaLine(state, media, info.path);
	}
}

void WorkerLoop(SharedState &state, TimedCountDownLatch &latch) {
	const auto guard = gsl::finally([&] {
		latch.countDown();
	});
	while (true) {
		if (state.stopExit.load() != 0) {
			return;
		}
		const auto item = PopItem(state);
		if (!item) {
			return;
		}
		ProcessItem(state, *item);
	}
}

} // namespace

void RunnerFeedEntries(
		const std::shared_ptr<JobStore> &store,
		int64 jobId,
		const std::vector<MediaEntry> &entries,
		const Fn<void(QueuedItem)> &feed) {
	for (const auto &entry : entries) {
		const auto peerId = uint64(entry.peerId.value);
		const auto msgId = entry.msgId.bare;
		const auto mediaId = int64(entry.mediaId);
		auto row = store->item(peerId, msgId, mediaId);
		if (!row) {
			store->addItem({
				.jobId = jobId,
				.peerId = peerId,
				.msgId = msgId,
				.mediaKind = entry.mediaKind,
				.mediaId = mediaId,
				.size = entry.fileSize,
			});
			row = store->item(peerId, msgId, mediaId);
		}
		auto queued = QueuedItem();
		queued.media = entry;
		queued.rowJobId = row ? row->jobId : jobId;
		queued.state = row ? row->state : ItemState::Pending;
		queued.attempts = row ? row->attempts : 0;
		queued.storedPath = row ? row->path : QString();
		feed(std::move(queued));
	}
}

RunnerStats RunJobRunner(
		const RunnerOptions &options,
		const Fn<void(const Fn<void(QueuedItem)> &feed)> &producer) {
	auto state = SharedState();
	state.options = &options;
	state.outDir = options.outDir;
	if (state.outDir.isEmpty()) {
		crl::on_main_sync([&] {
			state.outDir = AyuSync::pathForSave(options.session);
		});
	}
	const auto workers = std::max(1, options.parallel);
	auto latch = TimedCountDownLatch(workers);
	for (auto i = 1; i < workers; ++i) {
		crl::async([&state, &latch] {
			WorkerLoop(state, latch);
		});
	}
	const auto feed = [&state](QueuedItem item) {
		PushItem(state, std::move(item));
	};
	producer(feed);
	CloseQueue(state);
	WorkerLoop(state, latch);
	while (!latch.await(std::chrono::milliseconds(500))) {
	}
	auto result = RunnerStats();
	result.done = state.done.load();
	result.skipped = state.skipped.load();
	result.failed = state.failed.load();
	result.bytes = state.bytes.load();
	result.stopExit = state.stopExit.load();
	result.resumeNotBefore = crl::time(state.resumeNotBefore.load());
	result.errors = std::move(state.errors);
	if (state.suppressedErrors > 0) {
		result.errors.push_back(u"... and %1 more errors"_q
			.arg(state.suppressedErrors));
	}
	return result;
}

} // namespace Cli
