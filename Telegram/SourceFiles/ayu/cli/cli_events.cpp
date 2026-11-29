// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_events.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <atomic>
#include <cstdio>
#include <mutex>

namespace Cli {
namespace {

std::atomic<bool> gEnabled = false;
std::mutex gWriteMutex;

void EmitObject(const QJsonObject &object) {
	if (!gEnabled.load()) {
		return;
	}
	const auto line = QJsonDocument(object).toJson(QJsonDocument::Compact);
	const auto lock = std::lock_guard(gWriteMutex);
	std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
	std::fwrite("\n", 1, 1, stdout);
	std::fflush(stdout);
}

[[nodiscard]] const QString &ClassName(RequestClass cls) {
	static const auto resolve = u"resolve"_q;
	static const auto page = u"page"_q;
	static const auto file = u"file"_q;
	switch (cls) {
	case RequestClass::Resolve: return resolve;
	case RequestClass::Page: return page;
	}
	return file;
}

} // namespace

void SetJsonEventsEnabled(bool enabled) {
	gEnabled.store(enabled);
}

bool JsonEventsEnabled() {
	return gEnabled.load();
}

void EmitItemEvent(
		int64 jobId,
		const QString &peer,
		int64 msgId,
		const QString &state,
		const QString &path,
		int64 bytes) {
	auto object = QJsonObject();
	object.insert(u"event"_q, u"item"_q);
	object.insert(u"job"_q, double(jobId));
	object.insert(u"peer"_q, peer);
	object.insert(u"msg_id"_q, double(msgId));
	object.insert(u"state"_q, state);
	if (!path.isEmpty()) {
		object.insert(u"path"_q, path);
	}
	if (bytes > 0) {
		object.insert(u"bytes"_q, double(bytes));
	}
	EmitObject(object);
}

void EmitProgressEvent(
		int64 jobId,
		int64 msgId,
		int64 done,
		int64 total) {
	auto object = QJsonObject();
	object.insert(u"event"_q, u"progress"_q);
	object.insert(u"job"_q, double(jobId));
	object.insert(u"msg_id"_q, double(msgId));
	object.insert(u"done"_q, double(done));
	object.insert(u"total"_q, double(total));
	EmitObject(object);
}

void EmitFloodEvent(RequestClass cls, int seconds) {
	auto object = QJsonObject();
	object.insert(u"event"_q, u"flood"_q);
	object.insert(u"class"_q, ClassName(cls));
	object.insert(u"seconds"_q, seconds);
	EmitObject(object);
}

void EmitSummaryEvent(
		int64 jobId,
		int done,
		int skipped,
		int failed,
		int64 bytes) {
	auto object = QJsonObject();
	object.insert(u"event"_q, u"summary"_q);
	object.insert(u"job"_q, double(jobId));
	object.insert(u"done"_q, done);
	object.insert(u"skipped"_q, skipped);
	object.insert(u"failed"_q, failed);
	object.insert(u"bytes"_q, double(bytes));
	EmitObject(object);
}

} // namespace Cli
