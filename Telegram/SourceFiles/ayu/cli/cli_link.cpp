// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_link.h"

#include "base/qthelp_regex.h"
#include "base/qthelp_url.h"
#include "core/local_url_handlers.h"
#include "data/data_msg_id.h"

namespace Cli {
namespace {

[[nodiscard]] bool ValidDomain(const QString &domain) {
	return !!qthelp::regex_match(
		u"^[a-zA-Z0-9\\.\\_]+$"_q,
		domain,
		{});
}

[[nodiscard]] int64 ServerMsgIdOrZero(const QString &value) {
	const auto id = value.toLongLong();
	return IsServerMsgId(MsgId(id)) ? id : int64(0);
}

[[nodiscard]] std::optional<LinkTarget> ParseResolve(
		const QMap<QString, QString> &params) {
	auto domain = params.value(u"domain"_q);
	const auto appname = params.value(u"appname"_q);
	if (domain == u"s"_q && !appname.isEmpty()) {
		domain = appname;
	}
	if (!ValidDomain(domain)) {
		return std::nullopt;
	}
	const auto post = ServerMsgIdOrZero(params.value(u"post"_q));
	if (!post) {
		return std::nullopt;
	}
	return LinkTarget{
		.kind = LinkTarget::Kind::Resolve,
		.domain = domain,
		.post = post,
		.topic = ServerMsgIdOrZero(params.value(u"topic"_q)),
		.comment = ServerMsgIdOrZero(params.value(u"comment"_q)),
		.single = params.contains(u"single"_q),
	};
}

[[nodiscard]] std::optional<LinkTarget> ParsePrivatePost(
		const QMap<QString, QString> &params) {
	const auto channelId = params.value(u"channel"_q).toULongLong();
	const auto post = ServerMsgIdOrZero(params.value(u"post"_q));
	if (!channelId || !post) {
		return std::nullopt;
	}
	return LinkTarget{
		.kind = LinkTarget::Kind::PrivatePost,
		.channelId = channelId,
		.post = post,
		.topic = ServerMsgIdOrZero(params.value(u"topic"_q)),
		.comment = ServerMsgIdOrZero(params.value(u"comment"_q)),
		.single = params.contains(u"single"_q),
	};
}

} // namespace

std::optional<LinkTarget> ParseDownloadLink(const QString &text) {
	const auto trimmed = text.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	const auto local = Core::TryConvertUrlToLocal(trimmed);
	const auto delimiter = local.indexOf('?');
	if (delimiter < 0) {
		return std::nullopt;
	}
	const auto params = qthelp::url_parse_params(
		local.mid(delimiter + 1),
		qthelp::UrlParamNameTransform::ToLower);
	if (local.startsWith(u"tg://resolve?"_q, Qt::CaseInsensitive)) {
		return ParseResolve(params);
	} else if (local.startsWith(
			u"tg://privatepost?"_q,
			Qt::CaseInsensitive)) {
		return ParsePrivatePost(params);
	}
	return std::nullopt;
}

std::optional<PeerTarget> ParsePeerTarget(const QString &text) {
	auto trimmed = text.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	}
	if (trimmed.startsWith(u'@')) {
		trimmed = trimmed.mid(1);
	}
	if (const auto match = qthelp::regex_match(
			u"^-100(\\d+)$"_q,
			trimmed,
			{})) {
		return PeerTarget{ .channelId = match->captured(1).toULongLong() };
	} else if (ValidDomain(trimmed)) {
		return PeerTarget{ .username = trimmed };
	}
	const auto local = Core::TryConvertUrlToLocal(trimmed);
	const auto delimiter = local.indexOf('?');
	if (delimiter < 0) {
		return std::nullopt;
	}
	const auto params = qthelp::url_parse_params(
		local.mid(delimiter + 1),
		qthelp::UrlParamNameTransform::ToLower);
	if (local.startsWith(u"tg://resolve?"_q, Qt::CaseInsensitive)) {
		auto domain = params.value(u"domain"_q);
		const auto appname = params.value(u"appname"_q);
		if (domain == u"s"_q && !appname.isEmpty()) {
			domain = appname;
		}
		return ValidDomain(domain)
			? std::make_optional(PeerTarget{ .username = domain })
			: std::nullopt;
	} else if (local.startsWith(
			u"tg://privatepost?"_q,
			Qt::CaseInsensitive)) {
		const auto channelId = params.value(u"channel"_q).toULongLong();
		return channelId
			? std::make_optional(PeerTarget{ .channelId = channelId })
			: std::nullopt;
	}
	return std::nullopt;
}

} // namespace Cli
