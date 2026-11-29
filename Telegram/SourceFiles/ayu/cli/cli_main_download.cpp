// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_main.h"

#include "ayu/cli/cli_console.h"
#include "ayu/cli/cli_downloader.h"
#include "ayu/cli/cli_events.h"
#include "ayu/cli/cli_job_runner.h"
#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_sync.h"
#include "core/application.h"
#include "main/main_account.h"
#include "main/main_app_config.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "storage/download_manager_mtproto.h"
#include "rpl/producer.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTextStream>

#include <crl/crl_async.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <set>

namespace Cli {
namespace {

[[nodiscard]] QString JobKindName(JobKind kind) {
	switch (kind) {
	case JobKind::Link: return u"link"_q;
	case JobKind::Channel: return u"channel"_q;
	case JobKind::Range: return u"range"_q;
	}
	return u"unknown"_q;
}

[[nodiscard]] QString JobStateName(JobState state) {
	switch (state) {
	case JobState::Running: return u"running"_q;
	case JobState::Cooldown: return u"cooldown"_q;
	case JobState::Done: return u"done"_q;
	case JobState::Failed: return u"failed"_q;
	}
	return u"unknown"_q;
}

[[nodiscard]] QString SerializeLinkJob(
		const QStringList &links,
		const DownloadOptions &download) {
	auto array = QJsonArray();
	for (const auto &text : links) {
		array.append(text);
	}
	auto object = QJsonObject();
	object.insert(u"links"_q, array);
	object.insert(u"single"_q, download.single);
	object.insert(u"out"_q, download.outDir);
	object.insert(u"name"_q, download.nameTemplate);
	return QString::fromUtf8(
		QJsonDocument(object).toJson(QJsonDocument::Compact));
}

} // namespace

void Controller::startDownloadLink() {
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
	auto texts = _options.download.links;
	if (!_options.download.fromFile.isEmpty()) {
		auto file = QFile(_options.download.fromFile);
		if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
			PrintErrorLine(u"error: could not read --from-file"_q);
			return finish(Exit::kArgumentError);
		}
		auto stream = QTextStream(&file);
		while (!stream.atEnd()) {
			const auto line = stream.readLine().trimmed();
			if (!line.isEmpty() && !line.startsWith(u'#')) {
				texts.push_back(line);
			}
		}
	}
	auto targets = std::vector<LinkTarget>();
	for (const auto &text : texts) {
		const auto target = ParseDownloadLink(text);
		if (!target) {
			PrintErrorLine(u"error: '%1' is not a supported post link"_q.arg(
				text));
			return finish(Exit::kArgumentError);
		}
		targets.push_back(*target);
	}
	if (targets.empty()) {
		PrintErrorLine(u"error: no links to download"_q);
		return finish(Exit::kArgumentError);
	}
	auto distinct = std::set<QString>();
	for (const auto &target : targets) {
		if (!target.domain.isEmpty()) {
			distinct.insert(target.domain.toLower());
		}
	}
	if (_options.profile == RiskProfile::Safe
		&& distinct.size() > 20
		&& !_options.iKnow) {
		PrintErrorLine(u"error: this batch resolves %1 different usernames;"_q
			.arg(distinct.size()));
		PrintErrorLine(u"in the safe profile that needs the --i-know "
			"confirmation"_q);
		return finish(Exit::kArgumentError);
	}
	auto download = _options.download;
	download.links = texts;
	startDownloadLinkJob(
		std::move(targets),
		std::move(download),
		SerializeLinkJob(texts, download));
}

void Controller::startDownloadLinkJob(
		std::vector<LinkTarget> targets,
		DownloadOptions options,
		const QString &params,
		int64 jobId) {
	auto &domain = Core::App().domain();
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
	if (!jobId) {
		jobId = jobStore->createJob(JobKind::Link, 0, params);
		if (!jobId) {
			PrintErrorLine(u"error: could not create a resumable job"_q);
			return finish(Exit::kInternalError);
		}
	}

	const auto session = &account.session();
	if (session->frozen()) {
		PrintErrorLine(u"error: this account is frozen; downloads stopped"_q);
		return finish(Exit::kRiskStop);
	}
	const auto accountId = session->userId().bare;
	const auto dryRun = _options.dryRun;
	const auto cancelled = [] { return StopRequested(); };
	const auto governor = std::make_shared<RateGovernor>(_options.profile);
	const auto persistedBudget = jobStore->budgetWithin24h(accountId);
	governor->seedBudget(
		persistedBudget.first,
		persistedBudget.second,
		crl::now());
	const auto userParallel = std::clamp(_options.download.parallel, 1, 3);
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
		auto parallel = userParallel;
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
		const auto fetchStop = std::make_shared<std::atomic<int>>(0);
		const auto fetchResume = std::make_shared<std::atomic<int64>>(0);
		const auto fetchFailed = std::make_shared<std::atomic<int>>(0);
		const auto fetchErrors = std::make_shared<std::vector<QString>>();
		auto runnerOptions = RunnerOptions{
			.session = session,
			.store = jobStore,
			.governor = governor,
			.jobId = jobId,
			.accountId = accountId,
			.outDir = options.outDir,
			.nameTemplate = options.nameTemplate,
			.parallel = parallel,
			.writeMeta = options.writeMeta,
			.dryRun = dryRun,
			.cancelled = cancelled,
			.stopHint = [=] { return fetchStop->load(); },
			.stopHintResume = [=] { return crl::time(fetchResume->load()); },
		};
		const auto producer = [&](const Fn<void(QueuedItem)> &feed) {
			for (const auto &target : targets) {
				if (cancelled() || fetchStop->load()) {
					break;
				}
				const auto fetchOptions = FetchOptions{
					.single = options.single,
					.comments = (target.comment != 0),
					.governor = governor.get(),
					.cancelled = cancelled,
				};
				const auto fetched = FetchLinkMedia(
					session,
					target,
					fetchOptions);
				if (!fetched.error.isEmpty()) {
					fetchErrors->push_back(fetched.error);
					if (fetched.stop) {
						fetchStop->store(fetched.exitCode);
						fetchResume->store(int64(fetched.resumeNotBefore));
						break;
					}
					++(*fetchFailed);
					continue;
				}
				RunnerFeedEntries(jobStore, jobId, fetched.media, feed);
			}
		};
		const auto stats = RunJobRunner(runnerOptions, producer);
		auto errors = *fetchErrors;
		errors.insert(errors.end(), stats.errors.begin(), stats.errors.end());
		auto stopExit = stats.stopExit;
		auto resumeNotBefore = stats.resumeNotBefore;
		if (!stopExit && fetchStop->load()) {
			stopExit = fetchStop->load();
			resumeNotBefore = crl::time(fetchResume->load());
		}
		if (cancelled() && !stopExit) {
			stopExit = Exit::kInterrupted;
		}
		const auto done = stats.done;
		const auto skipped = stats.skipped;
		const auto failed = stats.failed + fetchFailed->load();
		crl::on_main([=] {
			_jobRunning = false;
			if (stopExit == Exit::kRiskStop) {
				jobStore->setJobState(
					jobId,
					JobState::Cooldown,
					resumeNotBefore);
			} else if (stopExit == Exit::kInterrupted) {
				jobStore->setJobState(jobId, JobState::Running);
			} else if (stopExit || failed) {
				jobStore->setJobState(jobId, JobState::Failed);
			} else {
				jobStore->setJobState(jobId, JobState::Done);
			}
			EmitSummaryEvent(jobId, done, skipped, failed, stats.bytes);
			PrintErrorLine(QString());
			for (const auto &error : errors) {
				PrintErrorLine(u"  failed: "_q + error);
			}
			if (dryRun) {
				PrintLine(u"job %1: planned: %2"_q.arg(jobId).arg(done));
			} else {
				PrintLine(u"job %1: done: %2, skipped: %3, failed: %4"_q
					.arg(jobId)
					.arg(done)
					.arg(skipped)
					.arg(failed));
			}
			if (stopExit) {
				return finish(stopExit);
			}
			finish(failed ? Exit::kPartialFailure : Exit::kOk);
		});
	});
}

void Controller::startJobsList() {
	const auto store = JobStore();
	if (!store.ok()) {
		PrintErrorLine(u"error: could not open the job store"_q);
		return finish(Exit::kInternalError);
	}
	const auto jobs = store.jobs();
	if (jobs.empty()) {
		PrintLine(u"no jobs"_q);
		return finish(Exit::kOk);
	}
	for (const auto &job : jobs) {
		const auto count = store.items(job.id).size();
		PrintLine(u"%1  %2  %3  items:%4  updated:%5"_q
			.arg(job.id)
			.arg(JobKindName(job.kind))
			.arg(JobStateName(job.state))
			.arg(count)
			.arg(QDateTime::fromMSecsSinceEpoch(job.updatedAt)
				.toString(Qt::ISODate)));
	}
	finish(Exit::kOk);
}

void Controller::startJobsForget() {
	auto store = JobStore();
	if (!store.ok()) {
		PrintErrorLine(u"error: could not open the job store"_q);
		return finish(Exit::kInternalError);
	}
	if (!store.job(_options.jobId)) {
		PrintErrorLine(u"error: job not found"_q);
		return finish(Exit::kArgumentError);
	}
	store.forgetJob(_options.jobId);
	PrintLine(u"forgot job %1"_q.arg(_options.jobId));
	finish(Exit::kOk);
}

void Controller::startJobsResume() {
	auto store = JobStore();
	if (!store.ok()) {
		PrintErrorLine(u"error: could not open the job store"_q);
		return finish(Exit::kInternalError);
	}
	const auto job = store.job(_options.jobId);
	if (!job) {
		PrintErrorLine(u"error: job not found"_q);
		return finish(Exit::kArgumentError);
	}
	if (job->state == JobState::Done) {
		PrintLine(u"job %1 is already done"_q.arg(job->id));
		return finish(Exit::kOk);
	}
	if (job->state == JobState::Cooldown
		&& job->resumeNotBefore > crl::now()
		&& !_options.ignoreCooldown) {
		PrintErrorLine(u"error: job %1 is cooling down until %2"_q
			.arg(job->id)
			.arg(QDateTime::fromMSecsSinceEpoch(job->resumeNotBefore)
				.toString(Qt::ISODate)));
		return finish(Exit::kRiskStop);
	}
	auto &domain = Core::App().domain();
	if (!domain.started()) {
		PrintErrorLine(u"error: local storage is not started"_q);
		return finish(Exit::kInternalError);
	}
	if (!ensureUnlocked()) {
		return;
	}
	if (!domain.active().sessionExists()) {
		PrintErrorLine(u"error: not logged in"_q);
		return finish(Exit::kAuthError);
	}
	if (job->kind != JobKind::Link) {
		auto peer = PeerTarget();
		auto topicRootId = int64(0);
		auto download = DownloadOptions();
		if (!ParseBatchParams(job->params, peer, topicRootId, download)) {
			PrintErrorLine(u"error: stored job params are invalid"_q);
			return finish(Exit::kInternalError);
		}
		startDownloadBatchJob(
			job->kind,
			peer,
			topicRootId,
			download,
			job->params,
			job->id);
		return;
	}
	const auto document = QJsonDocument::fromJson(job->params.toUtf8());
	const auto object = document.object();
	auto download = DownloadOptions();
	for (const auto value : object.value(u"links"_q).toArray()) {
		download.links.push_back(value.toString());
	}
	download.single = object.value(u"single"_q).toBool();
	download.outDir = object.value(u"out"_q).toString();
	download.nameTemplate = object.value(u"name"_q).toString();
	auto targets = std::vector<LinkTarget>();
	for (const auto &text : download.links) {
		const auto target = ParseDownloadLink(text);
		if (!target) {
			PrintErrorLine(u"error: stored job contains an invalid link"_q);
			return finish(Exit::kInternalError);
		}
		targets.push_back(*target);
	}
	if (targets.empty()) {
		PrintErrorLine(u"error: stored job contains no links"_q);
		return finish(Exit::kInternalError);
	}
	startDownloadLinkJob(
		std::move(targets),
		std::move(download),
		job->params,
		job->id);
}

} // namespace Cli
