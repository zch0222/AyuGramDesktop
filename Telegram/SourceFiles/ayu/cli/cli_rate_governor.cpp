// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_rate_governor.h"

#include "base/random.h"

#include <algorithm>
#include <limits>
#include <thread>

namespace Cli {
namespace {

constexpr auto kHour = crl::time(3600000);
constexpr auto kDay = crl::time(86400000);
constexpr auto kMaxInterval = crl::time(60000);
constexpr auto kSuccessesPerBackoff = 50;
constexpr auto kBackoffFactor = 0.8;
constexpr auto kFloodJitterMinMs = 1000;
constexpr auto kFloodJitterRangeMs = 4000;
constexpr auto kStallTimeout = crl::time(120000);
constexpr auto kMaxStalls = 3;
constexpr auto kAcquireSleepStepMs = 50;

constexpr std::array<RateGovernor::Tuning, 3> kSafe = {
	RateGovernor::Tuning{ crl::time(8000), crl::time(15000), 20 },
	RateGovernor::Tuning{ crl::time(2000), crl::time(3500), 0 },
	RateGovernor::Tuning{ crl::time(1500), crl::time(4000), 0 },
};
constexpr std::array<RateGovernor::Tuning, 3> kNormal = {
	RateGovernor::Tuning{ crl::time(3000), crl::time(6000), 60 },
	RateGovernor::Tuning{ crl::time(1000), crl::time(2000), 0 },
	RateGovernor::Tuning{ crl::time(500), crl::time(2000), 0 },
};
constexpr std::array<RateGovernor::Tuning, 3> kFast = {
	RateGovernor::Tuning{ crl::time(1000), crl::time(2000), 0 },
	RateGovernor::Tuning{ crl::time(500), crl::time(1000), 0 },
	RateGovernor::Tuning{ crl::time(200), crl::time(800), 0 },
};

[[nodiscard]] const std::array<RateGovernor::Tuning, 3> &Tunings(
		RiskProfile profile) {
	switch (profile) {
	case RiskProfile::Normal: return kNormal;
	case RiskProfile::Fast: return kFast;
	}
	return kSafe;
}

[[nodiscard]] int DailyFileLimit(RiskProfile profile) {
	switch (profile) {
	case RiskProfile::Normal: return 2000;
	case RiskProfile::Fast: return -1;
	}
	return 500;
}

[[nodiscard]] int64 DailyByteLimit(RiskProfile profile) {
	switch (profile) {
	case RiskProfile::Normal: return int64(80) * 1024 * 1024 * 1024;
	case RiskProfile::Fast: return -1;
	}
	return int64(20) * 1024 * 1024 * 1024;
}

[[nodiscard]] int ClassIndex(RequestClass cls) {
	return static_cast<int>(cls);
}

[[nodiscard]] double Uniform01() {
	return double(base::RandomValue<uint32>())
		/ double(std::numeric_limits<uint32>::max());
}

} // namespace

bool RiskProfileForName(const QString &name, RiskProfile &result) {
	if (name == u"safe"_q) {
		result = RiskProfile::Safe;
	} else if (name == u"normal"_q) {
		result = RiskProfile::Normal;
	} else if (name == u"fast"_q) {
		result = RiskProfile::Fast;
	} else {
		return false;
	}
	return true;
}

crl::time RateGovernor::SuspendThreshold(RiskProfile profile) {
	switch (profile) {
	case RiskProfile::Normal: return crl::time(900000);
	case RiskProfile::Fast: return crl::time(3600000);
	}
	return crl::time(300000);
}

RateGovernor::RateGovernor(RiskProfile profile)
: _profile(profile) {
}

const RateGovernor::Tuning &RateGovernor::tuning(
		RequestClass cls) const {
	return Tunings(_profile)[ClassIndex(cls)];
}

AcquirePlan RateGovernor::planAcquireLocked(
		RequestClass cls,
		crl::time now,
		double uniform01) const {
	if (now < _resumeNotBefore) {
		return {
			.suspended = true,
			.resumeNotBefore = _resumeNotBefore,
		};
	}
	const auto &tuned = tuning(cls);
	auto &state = _classes[ClassIndex(cls)];
	if (tuned.hourlyLimit > 0) {
		auto count = 0;
		for (const auto t : state.acquireTimes) {
			if (now - t < kHour) {
				++count;
			}
		}
		if (count >= tuned.hourlyLimit) {
			auto resumeAt = crl::time(0);
			for (const auto t : state.acquireTimes) {
				if (now - t < kHour) {
					resumeAt = t + kHour;
					break;
				}
			}
			return {
				.suspended = true,
				.resumeNotBefore = resumeAt,
				.reason = u"hourly limit"_q,
			};
		}
	}
	const auto minDelay = std::min(
		crl::time(tuned.minDelay * state.multiplier),
		kMaxInterval);
	const auto maxDelay = std::min(
		crl::time(tuned.maxDelay * state.multiplier),
		kMaxInterval);
	const auto interval = minDelay
		+ crl::time(uniform01 * double(maxDelay - minDelay));
	const auto wait = (state.lastAcquire > 0)
		? std::max(crl::time(0), state.lastAcquire + interval - now)
		: crl::time(0);
	return { .delay = wait };
}

void RateGovernor::commitAcquireLocked(RequestClass cls, crl::time now) {
	auto &state = _classes[ClassIndex(cls)];
	state.lastAcquire = now;
	state.acquireTimes.push_back(now);
	while (!state.acquireTimes.empty()
		&& now - state.acquireTimes.front() >= kHour) {
		state.acquireTimes.pop_front();
	}
}

AcquirePlan RateGovernor::planAcquire(
		RequestClass cls,
		crl::time now,
		double uniform01) const {
	const auto lock = std::lock_guard(_mutex);
	return planAcquireLocked(cls, now, uniform01);
}

void RateGovernor::commitAcquire(RequestClass cls, crl::time now) {
	const auto lock = std::lock_guard(_mutex);
	commitAcquireLocked(cls, now);
}

AcquirePlan RateGovernor::acquire(
		RequestClass cls,
		const Fn<bool()> &cancelled) {
	auto plan = AcquirePlan();
	{
		const auto lock = std::lock_guard(_mutex);
		const auto now = crl::now();
		plan = planAcquireLocked(cls, now, Uniform01());
		if (plan.suspended) {
			return plan;
		}
		commitAcquireLocked(cls, now + plan.delay);
	}
	auto remaining = plan.delay;
	while (remaining > 0) {
		if (cancelled && cancelled()) {
			break;
		}
		const auto step = std::min(remaining, crl::time(kAcquireSleepStepMs));
		std::this_thread::sleep_for(std::chrono::milliseconds(step));
		remaining -= step;
	}
	return plan;
}

FloodPlan RateGovernor::onFlood(
		RequestClass cls,
		int seconds,
		crl::time now,
		double uniform01) {
	const auto lock = std::lock_guard(_mutex);
	auto &state = _classes[ClassIndex(cls)];
	const auto &tuned = tuning(cls);
	state.multiplier = std::min(
		state.multiplier * 2,
		double(kMaxInterval) / double(std::max(tuned.minDelay, crl::time(1))));
	state.successStreak = 0;
	if (crl::time(seconds) * 1000 > SuspendThreshold(_profile)) {
		_resumeNotBefore = std::max(_resumeNotBefore, now + seconds * 1000);
		return {
			.suspend = true,
			.resumeNotBefore = _resumeNotBefore,
		};
	}
	return {
		.wait = crl::time(seconds) * 1000
			+ kFloodJitterMinMs
			+ crl::time(uniform01 * kFloodJitterRangeMs),
	};
}

FloodPlan RateGovernor::onFlood(RequestClass cls, int seconds) {
	return onFlood(cls, seconds, crl::now(), Uniform01());
}

void RateGovernor::onSuccess(RequestClass cls) {
	const auto lock = std::lock_guard(_mutex);
	auto &state = _classes[ClassIndex(cls)];
	if (++state.successStreak >= kSuccessesPerBackoff) {
		state.multiplier = std::max(1.0, state.multiplier * kBackoffFactor);
		state.successStreak = 0;
	}
}

double RateGovernor::multiplier(RequestClass cls) const {
	const auto lock = std::lock_guard(_mutex);
	return _classes[ClassIndex(cls)].multiplier;
}

void RateGovernor::suspendUntil(crl::time when) {
	const auto lock = std::lock_guard(_mutex);
	_resumeNotBefore = std::max(_resumeNotBefore, when);
}

crl::time RateGovernor::resumeNotBefore() const {
	const auto lock = std::lock_guard(_mutex);
	return _resumeNotBefore;
}

crl::time RateGovernor::cooldownRemaining(crl::time now) const {
	const auto lock = std::lock_guard(_mutex);
	return std::max(crl::time(0), _resumeNotBefore - now);
}

void RateGovernor::seedBudget(int files, int64 bytes, crl::time asOf) {
	const auto lock = std::lock_guard(_mutex);
	if (files > 0 || bytes > 0) {
		_budgetEvents.push_back({ asOf, { files, bytes } });
	}
}

bool RateGovernor::budgetExceeded(crl::time now) const {
	const auto lock = std::lock_guard(_mutex);
	const auto files = DailyFileLimit(_profile);
	const auto bytes = DailyByteLimit(_profile);
	return (files >= 0 && filesWithin24hLocked(now) >= files)
		|| (bytes >= 0 && bytesWithin24hLocked(now) >= bytes);
}

void RateGovernor::recordFileDone(int64 bytes, crl::time now) {
	const auto lock = std::lock_guard(_mutex);
	_budgetEvents.push_back({ now, { 1, bytes } });
	while (!_budgetEvents.empty()
		&& now - _budgetEvents.front().first >= kDay) {
		_budgetEvents.pop_front();
	}
}

int RateGovernor::filesWithin24hLocked(crl::time now) const {
	auto result = 0;
	for (const auto &[time, counts] : _budgetEvents) {
		if (now - time < kDay) {
			result += counts.first;
		}
	}
	return result;
}

int64 RateGovernor::bytesWithin24hLocked(crl::time now) const {
	auto result = int64(0);
	for (const auto &[time, counts] : _budgetEvents) {
		if (now - time < kDay) {
			result += counts.second;
		}
	}
	return result;
}

int RateGovernor::filesWithin24h(crl::time now) const {
	const auto lock = std::lock_guard(_mutex);
	return filesWithin24hLocked(now);
}

int64 RateGovernor::bytesWithin24h(crl::time now) const {
	const auto lock = std::lock_guard(_mutex);
	return bytesWithin24hLocked(now);
}

void RateGovernor::noteFileStarted(crl::time now) {
	const auto lock = std::lock_guard(_mutex);
	_fileActive = true;
	_lastFileProgress = now;
}

void RateGovernor::noteFileProgress(crl::time now) {
	const auto lock = std::lock_guard(_mutex);
	_lastFileProgress = now;
}

void RateGovernor::noteFileFinished() {
	const auto lock = std::lock_guard(_mutex);
	_fileActive = false;
}

StallVerdict RateGovernor::checkStall(crl::time now) {
	const auto lock = std::lock_guard(_mutex);
	if (!_fileActive || now - _lastFileProgress <= kStallTimeout) {
		return StallVerdict::Progressing;
	}
	if (++_stalls >= kMaxStalls) {
		return StallVerdict::StopJob;
	}
	_lastFileProgress = now;
	return StallVerdict::RetryFile;
}

StallVerdict RateGovernor::noteFileStalled() {
	const auto lock = std::lock_guard(_mutex);
	return (++_stalls >= kMaxStalls)
		? StallVerdict::StopJob
		: StallVerdict::RetryFile;
}

int RateGovernor::stallCount() const {
	const auto lock = std::lock_guard(_mutex);
	return _stalls;
}

void RateGovernor::notePremiumFlood() {
	const auto lock = std::lock_guard(_mutex);
	_forceSingleFile = true;
}

bool RateGovernor::forceSingleFile() const {
	const auto lock = std::lock_guard(_mutex);
	return _forceSingleFile;
}

int RateGovernor::noteUnclassifiedError() {
	const auto lock = std::lock_guard(_mutex);
	return ++_unclassifiedStreak;
}

void RateGovernor::noteClassifiedError() {
	const auto lock = std::lock_guard(_mutex);
	_unclassifiedStreak = 0;
}

int RateGovernor::unclassifiedStreak() const {
	const auto lock = std::lock_guard(_mutex);
	return _unclassifiedStreak;
}

} // namespace Cli
