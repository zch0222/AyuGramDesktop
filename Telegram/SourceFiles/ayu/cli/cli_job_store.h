// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

#include <crl/crl_time.h>

#include <optional>
#include <utility>
#include <vector>

namespace Cli {

enum class JobKind {
	Link,
	Channel,
	Range,
};

enum class JobState {
	Running,
	Cooldown,
	Done,
	Failed,
};

enum class ItemState {
	Pending,
	Done,
	Skipped,
	Failed,
};

struct JobRecord {
	int64 id = 0;
	JobKind kind = JobKind::Link;
	uint64 peerId = 0;
	QString params;
	int64 cursorOffsetId = 0;
	JobState state = JobState::Running;
	crl::time resumeNotBefore = 0;
	crl::time createdAt = 0;
	crl::time updatedAt = 0;
};

struct ItemRecord {
	int64 jobId = 0;
	uint64 peerId = 0;
	int64 msgId = 0;
	QString mediaKind;
	int64 mediaId = 0;
	int64 size = 0;
	QString path;
	ItemState state = ItemState::Pending;
	int attempts = 0;
	QString lastError;
};

// The resumable job list from docs/cli-plan.md §10, stored in
// <workdir>/tdata/ayucli.db next to the session data.
class JobStore final {
public:
	JobStore();
	~JobStore();

	[[nodiscard]] bool ok() const;

	int64 createJob(
		JobKind kind,
		uint64 peerId,
		const QString &params,
		crl::time now = crl::now());
	void setJobCursor(
		int64 jobId,
		int64 cursorOffsetId,
		crl::time now = crl::now());
	void setJobState(
		int64 jobId,
		JobState state,
		crl::time resumeNotBefore = 0,
		crl::time now = crl::now());
	[[nodiscard]] std::optional<JobRecord> job(int64 jobId) const;
	[[nodiscard]] std::vector<JobRecord> jobs() const;
	void forgetJob(int64 jobId);

	void addItem(const ItemRecord &item);
	void setItemState(
		int64 jobId,
		uint64 peerId,
		int64 msgId,
		int64 mediaId,
		ItemState state,
		const QString &path = QString(),
		const QString &error = QString());
	[[nodiscard]] std::optional<ItemRecord> item(
		uint64 peerId,
		int64 msgId,
		int64 mediaId) const;
	[[nodiscard]] std::vector<ItemRecord> items(int64 jobId) const;

	void recordBudget(
		uint64 accountId,
		int files,
		int64 bytes,
		crl::time now = crl::now());
	[[nodiscard]] std::pair<int, int64> budgetWithin24h(
		uint64 accountId,
		crl::time now = crl::now()) const;

private:
	bool _ok = false;

};

} // namespace Cli
