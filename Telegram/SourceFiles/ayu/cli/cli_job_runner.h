// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_rate_governor.h"
#include "ayu/cli/cli_sync.h"
#include "base/basic_types.h"

#include <memory>

namespace Main {
class Session;
} // namespace Main

namespace Cli {

struct QueuedItem {
	MediaEntry media;
	int64 rowJobId = 0;
	ItemState state = ItemState::Pending;
	int attempts = 0;
	QString storedPath;
	bool retried = false;
};

struct RunnerOptions {
	not_null<Main::Session*> session;
	std::shared_ptr<JobStore> store;
	std::shared_ptr<RateGovernor> governor;
	int64 jobId = 0;
	uint64 accountId = 0;
	QString outDir;
	QString nameTemplate;
	int parallel = 1;
	bool writeMeta = false;
	bool dryRun = false;
	Fn<bool()> cancelled;
	Fn<int()> stopHint;
	Fn<crl::time()> stopHintResume;
};

struct RunnerStats {
	int done = 0;
	int skipped = 0;
	int failed = 0;
	int64 bytes = 0;
	int stopExit = 0;
	crl::time resumeNotBefore = 0;
	std::vector<QString> errors;
};

void RunnerFeedEntries(
	const std::shared_ptr<JobStore> &store,
	int64 jobId,
	const std::vector<MediaEntry> &entries,
	const Fn<void(QueuedItem)> &feed);

// WHY: the producer runs on the calling thread and feeds queue entries
// while up to --parallel workers block inside AyuSync downloads; the
// engine itself only returns after every worker joined, so callers stay
// linear even though downloads overlap.
[[nodiscard]] RunnerStats RunJobRunner(
	const RunnerOptions &options,
	const Fn<void(const Fn<void(QueuedItem)> &feed)> &producer);

} // namespace Cli
