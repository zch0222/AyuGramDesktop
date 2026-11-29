// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_job_store.h"

#include "ayu/libs/sqlite/sqlite_orm.h"

#include <mutex>
#include <string>

using namespace sqlite_orm;

namespace Cli {
namespace {

using ID = long long;
constexpr auto kDay = crl::time(86400000);

struct JobRow {
	ID id = 0;
	int kind = 0;
	ID peerId = 0;
	std::string params;
	ID cursorOffsetId = 0;
	int state = 0;
	ID resumeNotBefore = 0;
	ID createdAt = 0;
	ID updatedAt = 0;
};

struct ItemRow {
	ID id = 0;
	ID jobId = 0;
	ID peerId = 0;
	ID msgId = 0;
	std::string mediaKind;
	ID mediaId = 0;
	ID size = 0;
	std::string path;
	int state = 0;
	int attempts = 0;
	std::string lastError;
};

struct BudgetRow {
	ID id = 0;
	ID accountId = 0;
	ID dayBucket = 0;
	int files = 0;
	ID bytes = 0;
};

auto makeCliStorage() {
	return make_storage(
		"./tdata/ayucli.db",
		make_table<JobRow>(
			"jobs",
			make_column("id", &JobRow::id, primary_key().autoincrement()),
			make_column("kind", &JobRow::kind),
			make_column("peer_id", &JobRow::peerId),
			make_column("params", &JobRow::params),
			make_column("cursor_offset_id", &JobRow::cursorOffsetId),
			make_column("state", &JobRow::state),
			make_column("resume_not_before", &JobRow::resumeNotBefore),
			make_column("created_at", &JobRow::createdAt),
			make_column("updated_at", &JobRow::updatedAt)
		),
		make_table<ItemRow>(
			"items",
			make_column("id", &ItemRow::id, primary_key().autoincrement()),
			make_column("job_id", &ItemRow::jobId),
			make_column("peer_id", &ItemRow::peerId),
			make_column("msg_id", &ItemRow::msgId),
			make_column("media_kind", &ItemRow::mediaKind),
			make_column("media_id", &ItemRow::mediaId),
			make_column("size", &ItemRow::size),
			make_column("path", &ItemRow::path),
			make_column("state", &ItemRow::state),
			make_column("attempts", &ItemRow::attempts),
			make_column("last_error", &ItemRow::lastError)
		),
		make_unique_index(
			"idx_items_peer_msg_media",
			column<ItemRow>(&ItemRow::peerId),
			column<ItemRow>(&ItemRow::msgId),
			column<ItemRow>(&ItemRow::mediaId)),
		make_index(
			"idx_items_job_id",
			column<ItemRow>(&ItemRow::jobId)),
		make_table<BudgetRow>(
			"budget",
			make_column("id", &BudgetRow::id, primary_key().autoincrement()),
			make_column("account_id", &BudgetRow::accountId),
			make_column("day_bucket", &BudgetRow::dayBucket),
			make_column("files", &BudgetRow::files),
			make_column("bytes", &BudgetRow::bytes)
		)
	);
}

using Storage = decltype(makeCliStorage());

Storage &StorageInstance() {
	static auto result = makeCliStorage();
	return result;
}

std::mutex &StorageMutex() {
	static auto result = std::mutex();
	return result;
}

[[nodiscard]] JobRecord ToJobRecord(const JobRow &row) {
	auto result = JobRecord();
	result.id = row.id;
	result.kind = static_cast<JobKind>(row.kind);
	result.peerId = uint64(row.peerId);
	result.params = QString::fromStdString(row.params);
	result.cursorOffsetId = row.cursorOffsetId;
	result.state = static_cast<JobState>(row.state);
	result.resumeNotBefore = crl::time(row.resumeNotBefore);
	result.createdAt = crl::time(row.createdAt);
	result.updatedAt = crl::time(row.updatedAt);
	return result;
}

[[nodiscard]] ItemRecord ToItemRecord(const ItemRow &row) {
	auto result = ItemRecord();
	result.jobId = row.jobId;
	result.peerId = uint64(row.peerId);
	result.msgId = row.msgId;
	result.mediaKind = QString::fromStdString(row.mediaKind);
	result.mediaId = row.mediaId;
	result.size = row.size;
	result.path = QString::fromStdString(row.path);
	result.state = static_cast<ItemState>(row.state);
	result.attempts = row.attempts;
	result.lastError = QString::fromStdString(row.lastError);
	return result;
}

} // namespace

JobStore::JobStore() {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		StorageInstance().sync_schema(true);
		_ok = true;
	} catch (const std::exception &ex) {
		LOG(("CLI: job store is unavailable: %1").arg(ex.what()));
	}
}

JobStore::~JobStore() = default;

bool JobStore::ok() const {
	return _ok;
}

int64 JobStore::createJob(
		JobKind kind,
		uint64 peerId,
		const QString &params,
		crl::time now) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		auto row = JobRow();
		row.kind = int(kind);
		row.peerId = int64(peerId);
		row.params = params.toStdString();
		row.state = int(JobState::Running);
		row.createdAt = now;
		row.updatedAt = now;
		auto &storage = StorageInstance();
		storage.insert(row);
		return storage.last_insert_rowid();
	} catch (const std::exception &ex) {
		LOG(("CLI: could not create a job: %1").arg(ex.what()));
		return 0;
	}
}

void JobStore::setJobCursor(
		int64 jobId,
		int64 cursorOffsetId,
		crl::time now) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		StorageInstance().update_all(
			set(
				c(&JobRow::cursorOffsetId) = cursorOffsetId,
				c(&JobRow::updatedAt) = int64(now)
			),
			where(c(&JobRow::id) == jobId));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not update the job cursor: %1").arg(ex.what()));
	}
}

void JobStore::setJobState(
		int64 jobId,
		JobState state,
		crl::time resumeNotBefore,
		crl::time now) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		StorageInstance().update_all(
			set(
				c(&JobRow::state) = int(state),
				c(&JobRow::resumeNotBefore) = int64(resumeNotBefore),
				c(&JobRow::updatedAt) = int64(now)
			),
			where(c(&JobRow::id) == jobId));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not update the job state: %1").arg(ex.what()));
	}
}

std::optional<JobRecord> JobStore::job(int64 jobId) const {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		const auto row = StorageInstance().get_pointer<JobRow>(jobId);
		return row ? std::make_optional(ToJobRecord(*row)) : std::nullopt;
	} catch (const std::exception &ex) {
		LOG(("CLI: could not read a job: %1").arg(ex.what()));
		return std::nullopt;
	}
}

std::vector<JobRecord> JobStore::jobs() const {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		const auto rows = StorageInstance().get_all<JobRow>(
			order_by(column<JobRow>(&JobRow::id)).desc());
		auto result = std::vector<JobRecord>();
		result.reserve(rows.size());
		for (const auto &row : rows) {
			result.push_back(ToJobRecord(row));
		}
		return result;
	} catch (const std::exception &ex) {
		LOG(("CLI: could not list jobs: %1").arg(ex.what()));
		return {};
	}
}

void JobStore::forgetJob(int64 jobId) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		auto &storage = StorageInstance();
		storage.remove_all<ItemRow>(
			where(c(&ItemRow::jobId) == jobId));
		storage.remove_all<JobRow>(
			where(c(&JobRow::id) == jobId));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not forget a job: %1").arg(ex.what()));
	}
}

void JobStore::addItem(const ItemRecord &item) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		auto &storage = StorageInstance();
		const auto existing = storage.get_all<ItemRow>(
			where(
				c(&ItemRow::peerId) == int64(item.peerId)
				&& c(&ItemRow::msgId) == item.msgId
				&& c(&ItemRow::mediaId) == item.mediaId),
			limit(1));
		if (!existing.empty()) {
			return;
		}
		auto row = ItemRow();
		row.jobId = item.jobId;
		row.peerId = int64(item.peerId);
		row.msgId = item.msgId;
		row.mediaKind = item.mediaKind.toStdString();
		row.mediaId = item.mediaId;
		row.size = item.size;
		row.path = item.path.toStdString();
		row.state = int(item.state);
		row.attempts = item.attempts;
		row.lastError = item.lastError.toStdString();
		storage.insert(row);
	} catch (const std::exception &ex) {
		LOG(("CLI: could not add a job item: %1").arg(ex.what()));
	}
}

void JobStore::setItemState(
		int64 jobId,
		uint64 peerId,
		int64 msgId,
		int64 mediaId,
		ItemState state,
		const QString &path,
		const QString &error) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		auto &storage = StorageInstance();
		const auto rows = storage.get_all<ItemRow>(
			where(
				c(&ItemRow::jobId) == jobId
				&& c(&ItemRow::peerId) == int64(peerId)
				&& c(&ItemRow::msgId) == msgId
				&& c(&ItemRow::mediaId) == mediaId),
			limit(1));
		if (rows.empty()) {
			return;
		}
		const auto &row = rows.front();
		storage.update_all(
			set(
				c(&ItemRow::state) = int(state),
				c(&ItemRow::path) = path.isEmpty()
					? row.path
					: path.toStdString(),
				c(&ItemRow::lastError) = error.toStdString(),
				c(&ItemRow::attempts) = row.attempts
					+ (state == ItemState::Failed ? 1 : 0)
			),
			where(c(&ItemRow::id) == row.id));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not update a job item: %1").arg(ex.what()));
	}
}

std::optional<ItemRecord> JobStore::item(
		uint64 peerId,
		int64 msgId,
		int64 mediaId) const {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		const auto rows = StorageInstance().get_all<ItemRow>(
			where(
				c(&ItemRow::peerId) == int64(peerId)
				&& c(&ItemRow::msgId) == msgId
				&& c(&ItemRow::mediaId) == mediaId),
			limit(1));
		return rows.empty()
			? std::nullopt
			: std::make_optional(ToItemRecord(rows.front()));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not read a job item: %1").arg(ex.what()));
		return std::nullopt;
	}
}

std::vector<ItemRecord> JobStore::items(int64 jobId) const {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		const auto rows = StorageInstance().get_all<ItemRow>(
			where(c(&ItemRow::jobId) == jobId),
			order_by(column<ItemRow>(&ItemRow::msgId)).asc());
		auto result = std::vector<ItemRecord>();
		result.reserve(rows.size());
		for (const auto &row : rows) {
			result.push_back(ToItemRecord(row));
		}
		return result;
	} catch (const std::exception &ex) {
		LOG(("CLI: could not list job items: %1").arg(ex.what()));
		return {};
	}
}

void JobStore::recordBudget(
		uint64 accountId,
		int files,
		int64 bytes,
		crl::time now) {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		auto &storage = StorageInstance();
		const auto bucket = int64(now / kDay);
		const auto rows = storage.get_all<BudgetRow>(
			where(
				c(&BudgetRow::accountId) == int64(accountId)
				&& c(&BudgetRow::dayBucket) == bucket),
			limit(1));
		if (rows.empty()) {
			auto row = BudgetRow();
			row.accountId = int64(accountId);
			row.dayBucket = bucket;
			row.files = files;
			row.bytes = bytes;
			storage.insert(row);
			return;
		}
		const auto &row = rows.front();
		storage.update_all(
			set(
				c(&BudgetRow::files) = row.files + files,
				c(&BudgetRow::bytes) = row.bytes + bytes
			),
			where(c(&BudgetRow::id) == row.id));
	} catch (const std::exception &ex) {
		LOG(("CLI: could not record the budget: %1").arg(ex.what()));
	}
}

std::pair<int, int64> JobStore::budgetWithin24h(
		uint64 accountId,
		crl::time now) const {
	const auto lock = std::lock_guard(StorageMutex());
	try {
		const auto current = int64(now / kDay);
		const auto first = int64((now - kDay) / kDay);
		const auto rows = StorageInstance().get_all<BudgetRow>(
			where(
				c(&BudgetRow::accountId) == int64(accountId)
				&& c(&BudgetRow::dayBucket) >= first
				&& c(&BudgetRow::dayBucket) <= current));
		auto files = 0;
		auto bytes = int64(0);
		for (const auto &row : rows) {
			files += row.files;
			bytes += row.bytes;
		}
		return { files, bytes };
	} catch (const std::exception &ex) {
		LOG(("CLI: could not read the budget: %1").arg(ex.what()));
		return { 0, 0 };
	}
}

} // namespace Cli
