// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_errors.h"

#include "ayu/cli/cli_main.h"

namespace Cli {
namespace {

[[nodiscard]] int FloodSeconds(const QString &type) {
	const auto underscore = type.lastIndexOf('_');
	return (underscore >= 0)
		? std::max(type.mid(underscore + 1).toInt(), 1)
		: 0;
}

} // namespace

ErrorVerdict ClassifyError(int32 code, const QString &type) {
	if (type.startsWith(u"FLOOD_WAIT_"_q)) {
		return { ErrorAction::FloodWait, FloodSeconds(type), 0 };
	} else if (type.startsWith(u"FLOOD_PREMIUM_WAIT_"_q)) {
		return { ErrorAction::PremiumFlood, FloodSeconds(type), 0 };
	} else if (type.startsWith(u"TAKEOUT_INIT_DELAY_"_q)) {
		return {
			ErrorAction::StopCooldown,
			FloodSeconds(type),
			Exit::kRiskStop,
		};
	} else if (type.startsWith(u"FROZEN_"_q) || type == u"PEER_FLOOD"_q) {
		return { ErrorAction::StopCooldown, 0, Exit::kRiskStop };
	} else if (type == u"AUTH_KEY_UNREGISTERED"_q
		|| type == u"SESSION_REVOKED"_q
		|| type.startsWith(u"USER_DEACTIVATED"_q)) {
		return { ErrorAction::StopAuth, 0, Exit::kAuthError };
	} else if (type == u"CHANNEL_PRIVATE"_q
		|| type == u"CHANNEL_INVALID"_q
		|| type == u"CHAT_FORBIDDEN"_q) {
		return { ErrorAction::SkipPeer, 0, 0 };
	} else if (type == u"USERNAME_NOT_OCCUPIED"_q
		|| type == u"USERNAME_INVALID"_q) {
		return { ErrorAction::SkipPeerCached, 0, 0 };
	} else if (type == u"MSG_ID_INVALID"_q
		|| type == u"MESSAGE_ID_INVALID"_q) {
		return { ErrorAction::SkipItem, 0, 0 };
	} else if (type.startsWith(u"FILE_REFERENCE_"_q)) {
		return { ErrorAction::FileReference, 0, 0 };
	} else if (code < 0 || code >= 500) {
		return { ErrorAction::TransportRetry, 0, 0 };
	}
	return { ErrorAction::Unknown, 0, Exit::kPartialFailure };
}

} // namespace Cli
