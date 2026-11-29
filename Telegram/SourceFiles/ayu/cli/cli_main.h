// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_link.h"
#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_options.h"
#include "rpl/lifetime.h"

#include <memory>
#include <vector>

namespace Main {
class Account;
} // namespace Main

namespace Cli {

class QrLogin;

namespace Exit {

inline constexpr int kOk = 0;
inline constexpr int kInternalError = 1;
inline constexpr int kArgumentError = 2;
inline constexpr int kAuthError = 3;
inline constexpr int kPartialFailure = 4;
inline constexpr int kRiskStop = 5;
inline constexpr int kInstanceBusy = 6;
inline constexpr int kInterrupted = 130;

} // namespace Exit

[[nodiscard]] bool Enabled();

[[nodiscard]] int ExitCode();
void SetExitCode(int code);

[[nodiscard]] const QString &Usage();

class Controller final {
public:
	Controller();
	~Controller();

	void start();
	void requestStop();

private:
	void finish(int code);
	void showHelp();
	void showStatus();
	[[nodiscard]] bool applyGlobalOptions();
	void startLogin();
	void startLogout();
	void startDownloadLink();
	void startDownloadLinkJob(
		std::vector<LinkTarget> targets,
		DownloadOptions options,
		const QString &params,
		int64 jobId = 0);
	void startDownloadChannel();
	void startDownloadRange();
	void startDownloadBatchJob(
		JobKind kind,
		PeerTarget peer,
		int64 topicRootId,
		DownloadOptions download,
		const QString &params,
		int64 jobId = 0);
	void startJobsList();
	void startJobsResume();
	void startJobsForget();
	[[nodiscard]] bool ensureUnlocked();
	[[nodiscard]] QString renderAccount(
		int index,
		Main::Account *account,
		bool active) const;

	Options _options;
	std::unique_ptr<QrLogin> _login;
	rpl::lifetime _lifetime;
	bool _finished = false;
	bool _jobRunning = false;
	int _stopRequests = 0;

};

[[nodiscard]] QString SerializeBatchParams(
	const PeerTarget &peer,
	int64 topicRootId,
	const DownloadOptions &download);
[[nodiscard]] bool ParseBatchParams(
	const QString &json,
	PeerTarget &peer,
	int64 &topicRootId,
	DownloadOptions &download);

void ApplyEarlyOptions();
void Start();
void RequestStop();

} // namespace Cli
