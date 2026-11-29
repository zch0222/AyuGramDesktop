// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_rate_governor.h"
#include "ayu/cli/cli_sync.h"
#include "base/basic_types.h"

namespace Main {
class Session;
} // namespace Main

namespace Cli {

struct DownloadRequest {
	not_null<Main::Session*> session;
	MediaEntry media;
	QString outDir;
	QString nameTemplate;
	QString reusePath;
	RateGovernor *governor = nullptr;
	Fn<bool()> cancelled;
	Fn<void(int64 offset, int64 total)> progress;
};

struct DownloadInfo {
	bool ok = false;
	bool skipped = false;
	bool cancelled = false;
	bool suspended = false;
	bool stalled = false;
	crl::time resumeNotBefore = 0;
	QString path;
	QString error;
};

// Runs on the orchestration worker thread: it resolves the final file name,
// checks the disk, acquires a file token from the governor and then uses the
// AyuSync blocking download so the MTP and download stacks stay untouched.
[[nodiscard]] DownloadInfo DownloadMedia(const DownloadRequest &request);

} // namespace Cli
