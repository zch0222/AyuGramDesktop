// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

#include <crl/crl_time.h>

#include <array>
#include <deque>
#include <mutex>
#include <utility>

namespace Cli {

enum class RequestClass {
	Resolve,
	Page,
	File,
};

enum class RiskProfile {
	Safe,
	Normal,
	Fast,
};

[[nodiscard]] bool RiskProfileForName(
	const QString &name,
	RiskProfile &result);

struct AcquirePlan {
	crl::time delay = 0;
	bool suspended = false;
	crl::time resumeNotBefore = 0;
	QString reason;
};

struct FloodPlan {
	bool suspend = false;
	crl::time wait = 0;
	crl::time resumeNotBefore = 0;
};

enum class StallVerdict {
	Progressing,
	RetryFile,
	StopJob,
};

// WHY: every decision takes an explicit clock and a [0,1) uniform sample
// so the state machine is deterministic under test; acquire() is the only
// blocking wrapper and belongs on the orchestration worker thread. All
// public methods lock internally, because parallel download workers share
// one governor: acquire() reserves its fire time under the mutex before
// sleeping, so concurrent callers chain their pacing correctly.
class RateGovernor final {
public:
	struct Tuning {
		crl::time minDelay = 0;
		crl::time maxDelay = 0;
		int hourlyLimit = 0;
	};

	explicit RateGovernor(RiskProfile profile);

	[[nodiscard]] AcquirePlan planAcquire(
		RequestClass cls,
		crl::time now,
		double uniform01) const;
	void commitAcquire(RequestClass cls, crl::time now);
	AcquirePlan acquire(
		RequestClass cls,
		const Fn<bool()> &cancelled = Fn<bool()>());

	[[nodiscard]] FloodPlan onFlood(
		RequestClass cls,
		int seconds,
		crl::time now,
		double uniform01);
	[[nodiscard]] FloodPlan onFlood(RequestClass cls, int seconds);
	void onSuccess(RequestClass cls);
	[[nodiscard]] double multiplier(RequestClass cls) const;

	void suspendUntil(crl::time when);
	[[nodiscard]] crl::time resumeNotBefore() const;
	[[nodiscard]] crl::time cooldownRemaining(crl::time now) const;

	void seedBudget(int files, int64 bytes, crl::time asOf);
	[[nodiscard]] bool budgetExceeded(crl::time now) const;
	void recordFileDone(int64 bytes, crl::time now);
	[[nodiscard]] int filesWithin24h(crl::time now) const;
	[[nodiscard]] int64 bytesWithin24h(crl::time now) const;

	void noteFileStarted(crl::time now);
	void noteFileProgress(crl::time now);
	void noteFileFinished();
	[[nodiscard]] StallVerdict checkStall(crl::time now);
	[[nodiscard]] StallVerdict noteFileStalled();
	[[nodiscard]] int stallCount() const;

	void notePremiumFlood();
	[[nodiscard]] bool forceSingleFile() const;

	int noteUnclassifiedError();
	void noteClassifiedError();
	[[nodiscard]] int unclassifiedStreak() const;

	[[nodiscard]] static crl::time SuspendThreshold(RiskProfile profile);

private:
	struct ClassState {
		double multiplier = 1.0;
		int successStreak = 0;
		crl::time lastAcquire = 0;
		std::deque<crl::time> acquireTimes;
	};

	[[nodiscard]] const Tuning &tuning(RequestClass cls) const;
	[[nodiscard]] AcquirePlan planAcquireLocked(
		RequestClass cls,
		crl::time now,
		double uniform01) const;
	void commitAcquireLocked(RequestClass cls, crl::time now);
	[[nodiscard]] int filesWithin24hLocked(crl::time now) const;
	[[nodiscard]] int64 bytesWithin24hLocked(crl::time now) const;

	mutable std::mutex _mutex;
	std::array<ClassState, 3> _classes;
	RiskProfile _profile = RiskProfile::Safe;
	crl::time _resumeNotBefore = 0;

	std::deque<std::pair<crl::time, std::pair<int, int64>>> _budgetEvents;
	crl::time _lastFileProgress = 0;
	bool _fileActive = false;
	int _stalls = 0;

	bool _forceSingleFile = false;
	int _unclassifiedStreak = 0;

};

} // namespace Cli
