// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_rate_governor.h"
#include "base/basic_types.h"

namespace Cli {

void SetJsonEventsEnabled(bool enabled);
[[nodiscard]] bool JsonEventsEnabled();

void EmitItemEvent(
	int64 jobId,
	const QString &peer,
	int64 msgId,
	const QString &state,
	const QString &path,
	int64 bytes);
void EmitProgressEvent(
	int64 jobId,
	int64 msgId,
	int64 done,
	int64 total);
void EmitFloodEvent(RequestClass cls, int seconds);
void EmitSummaryEvent(
	int64 jobId,
	int done,
	int skipped,
	int failed,
	int64 bytes);

} // namespace Cli
