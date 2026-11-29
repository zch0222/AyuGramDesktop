/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "test/test_cli.h"

#ifdef _DEBUG

#include "ayu/cli/cli_errors.h"
#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_link.h"
#include "ayu/cli/cli_main.h"
#include "ayu/cli/cli_message_source.h"
#include "ayu/cli/cli_naming.h"
#include "ayu/cli/cli_options.h"
#include "ayu/cli/cli_rate_governor.h"
#include "test/test_log.h"
#include "test/test_runner.h"

#include <QtCore/QDateTime>

namespace Test {
namespace {

// One table-driven observation: |what| names the case, |ok| the verdict,
// |details| the actual reading, printed on PASS and FAIL alike.
struct Row {
	QString what;
	bool ok = false;
	QString details;
};

[[nodiscard]] QString RenderLinkTarget(
		const std::optional<Cli::LinkTarget> &target) {
	if (!target) {
		return u"invalid"_q;
	}
	return u"%1 domain=%2 channel=%3 post=%4 topic=%5 comment=%6 single=%7"_q
		.arg(target->kind == Cli::LinkTarget::Kind::Resolve
			? u"resolve"_q
			: u"privatepost"_q)
		.arg(target->domain)
		.arg(target->channelId)
		.arg(target->post)
		.arg(target->topic)
		.arg(target->comment)
		.arg(target->single ? 1 : 0);
}

[[nodiscard]] QString RenderPeerTarget(
		const std::optional<Cli::PeerTarget> &target) {
	if (!target) {
		return u"invalid"_q;
	}
	return u"username=%1 channel=%2"_q
		.arg(target->username)
		.arg(target->channelId);
}

void AppendLinkRows(std::vector<Row> &rows) {
	static const struct {
		QString input;
		bool valid = true;
		Cli::LinkTarget::Kind kind = Cli::LinkTarget::Kind::Resolve;
		QString domain;
		uint64 channelId = 0;
		int64 post = 0;
		int64 topic = 0;
		int64 comment = 0;
		bool single = false;
	} kCases[] = {
		{ u"https://t.me/name/123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"t.me/name/123?single"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123, 0, 0, true },
		{ u"https://t.me/name/123?comment=456"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123, 0, 456 },
		{ u"https://t.me/name/5/123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123, 5 },
		{ u"https://t.me/c/1234567890/123"_q, true,
			Cli::LinkTarget::Kind::PrivatePost, {}, 1234567890, 123 },
		{ u"https://t.me/c/1234567890/7/123"_q, true,
			Cli::LinkTarget::Kind::PrivatePost, {}, 1234567890, 123, 7 },
		{ u"https://telegram.me/name/123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"https://telegram.dog/name/123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"https://name.t.me/123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"tg://resolve?domain=name&post=123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"tg://resolve?domain=s&appname=name&post=123"_q, true,
			Cli::LinkTarget::Kind::Resolve, u"name"_q, 0, 123 },
		{ u"tg://privatepost?channel=42&post=123"_q, true,
			Cli::LinkTarget::Kind::PrivatePost, {}, 42, 123 },
		{ u"https://t.me/name"_q, false },
		{ u"https://t.me/name/abc"_q, false },
		{ u"https://t.me/name/0"_q, false },
		{ u"https://t.me/c/1234567890"_q, false },
		{ u"https://t.me/joinchat/AAAbbb"_q, false },
		{ u"https://example.com/name/123"_q, false },
		{ u"tg://join?invite=AAAbbb"_q, false },
		{ u""_q, false },
	};
	for (const auto &row : kCases) {
		const auto parsed = Cli::ParseDownloadLink(row.input);
		auto ok = parsed.has_value() == row.valid;
		if (ok && row.valid) {
			ok = parsed->kind == row.kind
				&& parsed->domain == row.domain
				&& parsed->channelId == row.channelId
				&& parsed->post == row.post
				&& parsed->topic == row.topic
				&& parsed->comment == row.comment
				&& parsed->single == row.single;
		}
		rows.push_back({
			u"cli link '%1'"_q.arg(row.input),
			ok,
			u"expected %1 got %2"_q.arg(
				row.valid ? u"valid"_q : u"invalid"_q,
				RenderLinkTarget(parsed)),
		});
	}
}

void AppendPeerRows(std::vector<Row> &rows) {
	static const struct {
		QString input;
		bool valid = true;
		QString username;
		uint64 channelId = 0;
	} kCases[] = {
		{ u"@somechannel"_q, true, u"somechannel"_q },
		{ u"somechannel"_q, true, u"somechannel"_q },
		{ u"-1001234567890"_q, true, {}, 1234567890 },
		{ u"https://t.me/name"_q, true, u"name"_q },
		{ u"https://t.me/name/123"_q, true, u"name"_q },
		{ u"https://t.me/c/1234567890/123"_q, true, {}, 1234567890 },
		{ u"@"_q, false },
		{ u"@@@"_q, false },
		{ u"https://t.me/joinchat/AAAbbb"_q, false },
		{ u""_q, false },
	};
	for (const auto &row : kCases) {
		const auto parsed = Cli::ParsePeerTarget(row.input);
		auto ok = parsed.has_value() == row.valid;
		if (ok && row.valid) {
			ok = parsed->username == row.username
				&& parsed->channelId == row.channelId;
		}
		rows.push_back({
			u"cli peer '%1'"_q.arg(row.input),
			ok,
			u"expected %1 got %2"_q.arg(
				row.valid ? u"valid"_q : u"invalid"_q,
				RenderPeerTarget(parsed)),
		});
	}
}

[[nodiscard]] QString RenderParse(
		const Cli::ParsedOptions &parsed) {
	if (!parsed.ok()) {
		return u"error '%1'"_q.arg(parsed.error);
	}
	const auto &o = parsed.options;
	return u"command=%1 profile=%2 json=%3"_q
		.arg(int(o.command))
		.arg(int(o.profile))
		.arg(o.json ? 1 : 0);
}

void AppendOptionRows(std::vector<Row> &rows) {
	const auto push = [&](
			const QStringList &args,
			bool expectOk,
			const QString &label) {
		const auto parsed = Cli::ParseOptions(args);
		rows.push_back({
			u"cli options '%1'"_q.arg(label),
			parsed.ok() == expectOk,
			RenderParse(parsed),
		});
		return parsed;
	};

	push({ u"login"_q }, true, u"login"_q);
	{
		const auto parsed = push(
			{ u"login"_q, u"--add-account"_q, u"--timeout=60"_q,
				u"--qr"_q, u"png"_q, u"f.png"_q, u"--password-stdin"_q,
				u"--print-qr-link"_q },
			true,
			u"login flags"_q);
		const auto &login = parsed.options.login;
		rows.push_back({
			u"cli options: login flags land"_q,
			login.addAccount
				&& login.timeoutSeconds == 60
				&& login.qrMode == Cli::QrMode::PngFile
				&& login.qrFile == u"f.png"_q
				&& login.passwordStdin
				&& login.printQrLink,
			u"add=%1 timeout=%2 qr=%3 file=%4 pass=%5 print=%6"_q
				.arg(login.addAccount ? 1 : 0)
				.arg(login.timeoutSeconds)
				.arg(int(login.qrMode))
				.arg(login.qrFile)
				.arg(login.passwordStdin ? 1 : 0)
				.arg(login.printQrLink ? 1 : 0),
		});
	}
	push({ u"login"_q, u"--qr"_q, u"utf8"_q }, true, u"login qr utf8"_q);
	push({ u"login"_q, u"--qr=bogus"_q }, false, u"login qr bogus"_q);
	push({ u"login"_q, u"--timeout"_q, u"0"_q }, false, u"login timeout 0"_q);
	push({ u"status"_q }, true, u"status"_q);
	push({ u"logout"_q }, true, u"logout"_q);
	push({ u"status"_q, u"extra"_q }, false, u"status extra"_q);
	push({ u"help"_q }, true, u"help"_q);
	push({ u"--help"_q }, true, u"--help"_q);
	push({}, false, u"no args"_q);
	push({ u"frobnicate"_q }, false, u"unknown command"_q);
	push({ u"download"_q }, false, u"download alone"_q);

	{
		const auto parsed = push(
			{ u"download"_q, u"link"_q, u"u1"_q, u"u2"_q, u"--out"_q, u"d"_q,
				u"--single"_q, u"--write-meta"_q, u"--resume"_q },
			true,
			u"download link"_q);
		const auto &d = parsed.options.download;
		rows.push_back({
			u"cli options: download link fields land"_q,
			d.links == QStringList{ u"u1"_q, u"u2"_q }
				&& d.outDir == u"d"_q
				&& d.single && d.writeMeta && d.resume,
			u"links=%1 out=%2 single=%3 meta=%4 resume=%5"_q
				.arg(d.links.size())
				.arg(d.outDir)
				.arg(d.single ? 1 : 0)
				.arg(d.writeMeta ? 1 : 0)
				.arg(d.resume ? 1 : 0),
		});
	}
	push({ u"download"_q, u"link"_q }, false, u"link needs urls"_q);
	push(
		{ u"download"_q, u"link"_q, u"--from-file"_q, u"f.txt"_q },
		true,
		u"link from-file"_q);
	push(
		{ u"download"_q, u"range"_q, u"a"_q, u"b"_q },
		true,
		u"download range"_q);
	push(
		{ u"download"_q, u"range"_q, u"a"_q },
		false,
		u"range needs two"_q);
	push(
		{ u"download"_q, u"channel"_q },
		false,
		u"channel needs peer"_q);
	push(
		{ u"download"_q, u"channel"_q, u"a"_q, u"b"_q },
		false,
		u"channel one peer"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--type"_q, u"bogus"_q },
		false,
		u"type bogus"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--parallel"_q, u"4"_q },
		false,
		u"parallel 4"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--parallel"_q, u"2"_q },
		true,
		u"parallel 2"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--from-id"_q, u"9"_q,
			u"--to-id"_q, u"3"_q },
		false,
		u"inverted ids"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--since"_q, u"2026-02-30"_q },
		false,
		u"bogus date"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--since"_q, u"2026-02-28"_q },
		true,
		u"date ok"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--limit"_q, u"0"_q },
		false,
		u"limit 0"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--engine"_q, u"takeout"_q },
		true,
		u"takeout"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--engine"_q, u"bogus"_q },
		false,
		u"engine bogus"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--name"_q, u"{bad}"_q },
		false,
		u"bad name var"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--out"_q },
		false,
		u"missing value"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--frobnicate"_q, u"1"_q },
		false,
		u"unknown option"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--profile"_q, u"normal"_q,
			u"--json"_q, u"--dry-run"_q, u"--proxy"_q,
			u"tg://socks?server=x"_q },
		true,
		u"global options"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--profile"_q,
			u"bogus"_q },
		false,
		u"profile bogus"_q);
	push(
		{ u"download"_q, u"channel"_q, u"@c"_q, u"--proxy"_q, u"http://x"_q },
		false,
		u"proxy http"_q);
	push({ u"jobs"_q, u"list"_q }, true, u"jobs list"_q);
	push(
		{ u"jobs"_q, u"resume"_q, u"7"_q },
		true,
		u"jobs resume"_q);
	push(
		{ u"jobs"_q, u"resume"_q, u"x"_q },
		false,
		u"jobs resume x"_q);
	push(
		{ u"jobs"_q, u"resume"_q, u"7"_q, u"extra"_q },
		false,
		u"jobs resume extra"_q);
	push(
		{ u"jobs"_q, u"forget"_q, u"3"_q },
		true,
		u"jobs forget"_q);

	{
		static const struct {
			QString name;
			Cli::MediaKind kind;
		} kKinds[] = {
			{ u"video"_q, Cli::MediaKind::Video },
			{ u"photo"_q, Cli::MediaKind::Photo },
			{ u"photo-video"_q, Cli::MediaKind::PhotoVideo },
			{ u"document"_q, Cli::MediaKind::Document },
			{ u"audio"_q, Cli::MediaKind::Audio },
			{ u"voice"_q, Cli::MediaKind::Voice },
			{ u"round"_q, Cli::MediaKind::Round },
			{ u"gif"_q, Cli::MediaKind::Gif },
			{ u"all"_q, Cli::MediaKind::All },
		};
		for (const auto &row : kKinds) {
			const auto kind = Cli::MediaKindForName(row.name);
			rows.push_back({
				u"cli --type '%1'"_q.arg(row.name),
				kind && *kind == row.kind,
				kind
					? QString::number(int(*kind))
					: u"unmapped"_q,
			});
		}
		rows.push_back({
			u"cli --type 'bogus'"_q,
			!Cli::MediaKindForName(u"bogus"_q),
			u"unmapped"_q,
		});
	}
	{
		static const struct {
			QString text;
			int64 value = -1;
		} kSizes[] = {
			{ u"500"_q, 500 },
			{ u"512K"_q, 512LL << 10 },
			{ u"10M"_q, 10LL << 20 },
			{ u"2G"_q, 2LL << 30 },
			{ u"1.5M"_q, -1 },
			{ u"abc"_q, -1 },
			{ u""_q, -1 },
		};
		for (const auto &row : kSizes) {
			const auto size = Cli::ParseSizeLimit(row.text);
			rows.push_back({
				u"cli size '%1'"_q.arg(row.text),
				(row.value < 0) ? !size : (size && *size == row.value),
				size ? QString::number(*size) : u"invalid"_q,
			});
		}
	}
}

void AppendNamingRows(std::vector<Row> &rows) {
	{
		static const struct {
			QString templ;
			bool valid = true;
		} kTemplates[] = {
			{ u"{peer}/{msg_id}_{filename}"_q },
			{ u"{date:yyyyMMdd}/{peer_id}"_q },
			{ u"{{peer}}/{msg_id}"_q },
			{ u"{bogus}"_q, false },
			{ u"{peer"_q, false },
			{ u"a}b"_q, false },
			{ u"{peer:x}"_q, false },
		};
		for (const auto &row : kTemplates) {
			const auto error = Cli::ValidateNameTemplate(row.templ);
			rows.push_back({
				u"cli name template '%1'"_q.arg(row.templ),
				error.isEmpty() == row.valid,
				error.isEmpty() ? u"valid"_q : error,
			});
		}
	}
	{
		const auto vars = Cli::NameVars{
			.peer = u"@chan"_q,
			.peerId = 555,
			.msgId = 123,
			.groupId = 9,
			.filename = u"a b.mp4"_q,
			.extension = u"mp4"_q,
			.docId = 7,
			.dc = 2,
			.date = QDateTime(QDate(2026, 1, 2), QTime(13, 4, 5)),
		};
		static const struct {
			QString templ;
			QString expected;
		} kRenders[] = {
			{ u"{peer}/{msg_id}_{filename}"_q, u"@chan/123_a b.mp4"_q },
			{ u"{doc_id}{ext}"_q, u"7.mp4"_q },
			{ u"{date:yyyyMMdd}-{msg_id}"_q, u"20260102-123"_q },
			{ u"{peer_id}_{dc}_{group_id}"_q, u"555_2_9"_q },
			{ u"{{peer}}"_q, u"{peer}"_q },
		};
		for (const auto &row : kRenders) {
			const auto rendered = Cli::RenderNameTemplate(row.templ, vars);
			rows.push_back({
				u"cli render '%1'"_q.arg(row.templ),
				rendered == row.expected,
				u"expected '%1' got '%2'"_q.arg(row.expected, rendered),
			});
		}
		const auto emptyGroup = Cli::RenderNameTemplate(
			u"{group_id}"_q,
			{});
		rows.push_back({
			u"cli render empty group_id"_q,
			emptyGroup.isEmpty(),
			u"'%1'"_q.arg(emptyGroup),
		});
	}
	{
		const auto traversal = Cli::BuildRelativePath(
			u"{filename}"_q,
			{ .filename = u"..\\..\\evil?.mp4"_q });
		auto badSegments = false;
		for (const auto &segment : traversal.split(u'/')) {
			if (segment.isEmpty()
				|| segment == u"."_q
				|| segment == u".."_q
				|| segment.indexOf(
					QRegularExpression(u"[<>:\"/\\\\|?*]"_q)) >= 0) {
				badSegments = true;
			}
		}
		rows.push_back({
			u"cli relative path cleans traversal and banned chars"_q,
			!badSegments && !traversal.isEmpty(),
			traversal,
		});
		const auto nested = Cli::BuildRelativePath(
			u"{peer}/{msg_id}_{filename}"_q,
			{ .peer = u"@c h"_q, .msgId = 5, .filename = u"x.mp4"_q });
		const auto segments = nested.split(u'/');
		rows.push_back({
			u"cli relative path keeps template structure"_q,
			segments.size() == 2 && segments.at(1).endsWith(u"x.mp4"_q),
			nested,
		});
	}
	{
		const auto exists = [](const QString &path) {
			return path == u"d/f.mp4"_q || path == u"d/f (2).mp4"_q;
		};
		const auto third = Cli::NextAvailablePath(u"d"_q, u"f.mp4"_q, exists);
		rows.push_back({
			u"cli dedup moves to (3)"_q,
			third == u"d/f (3).mp4"_q,
			third,
		});
		const auto fresh = Cli::NextAvailablePath(
			u"d/"_q,
			u"f.mp4"_q,
			exists);
		rows.push_back({
			u"cli dedup tolerates a trailing-slash directory"_q,
			fresh == u"d/f (3).mp4"_q,
			fresh,
		});
		const auto nested = Cli::NextAvailablePath(
			u"d"_q,
			u"sub/f.txt"_q,
			[](const QString &path) { return path == u"d/sub/f.txt"_q; });
		rows.push_back({
			u"cli dedup works inside subfolders"_q,
			nested == u"d/sub/f (2).txt"_q,
			nested,
		});
	}
}

void AppendGovernorPacingRows(std::vector<Row> &rows) {
	const auto t0 = crl::time(1000000);
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		const auto first = governor.planAcquire(
			Cli::RequestClass::Resolve,
			t0,
			0.0);
		rows.push_back({
			u"governor: first acquire is immediate"_q,
			!first.suspended && first.delay == 0,
			u"suspended=%1 delay=%2"_q.arg(first.suspended ? 1 : 0)
				.arg(first.delay),
		});
		governor.commitAcquire(Cli::RequestClass::Resolve, t0);
		const auto atMin = governor.planAcquire(
			Cli::RequestClass::Resolve,
			t0,
			0.0);
		const auto atMid = governor.planAcquire(
			Cli::RequestClass::Resolve,
			t0,
			0.5);
		rows.push_back({
			u"governor: safe resolve paces inside 8-15s"_q,
			atMin.delay == 8000 && atMid.delay == 11500,
			u"min=%1 mid=%2"_q.arg(atMin.delay).arg(atMid.delay),
		});
		const auto other = governor.planAcquire(
			Cli::RequestClass::Page,
			t0,
			0.0);
		rows.push_back({
			u"governor: pacing state is per request class"_q,
			!other.suspended && other.delay == 0,
			u"page delay=%1"_q.arg(other.delay),
		});
		governor.suspendUntil(t0 + 500);
		const auto suspended = governor.planAcquire(
			Cli::RequestClass::Page,
			t0,
			0.0);
		rows.push_back({
			u"governor: a suspend blocks every class"_q,
			suspended.suspended
				&& suspended.resumeNotBefore == t0 + 500
				&& governor.cooldownRemaining(t0) == 500,
			u"resume=%1 remaining=%2"_q
				.arg(suspended.resumeNotBefore)
				.arg(governor.cooldownRemaining(t0)),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		for (auto i = 0; i < 20; ++i) {
			governor.commitAcquire(
				Cli::RequestClass::Resolve,
				t0 + i);
		}
		const auto capped = governor.planAcquire(
			Cli::RequestClass::Resolve,
			t0 + 19,
			0.0);
		rows.push_back({
			u"governor: safe resolve hits its 20/hour cap"_q,
			capped.suspended
				&& capped.resumeNotBefore == t0 + 3600000,
			u"suspended=%1 resume=%2 reason='%3'"_q
				.arg(capped.suspended ? 1 : 0)
				.arg(capped.resumeNotBefore)
				.arg(capped.reason),
		});
		const auto page = governor.planAcquire(
			Cli::RequestClass::Page,
			t0 + 19,
			0.0);
		rows.push_back({
			u"governor: the hourly cap does not touch other classes"_q,
			!page.suspended,
			u"page suspended=%1"_q.arg(page.suspended ? 1 : 0),
		});
	}
}

void AppendGovernorAdaptRows(std::vector<Row> &rows) {
	const auto t0 = crl::time(1000000);
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Normal);
		governor.commitAcquire(Cli::RequestClass::Page, t0);
		const auto flood = governor.onFlood(
			Cli::RequestClass::Page,
			10,
			t0,
			0.0);
		rows.push_back({
			u"governor: a 10s flood waits flood+jitter and doubles"_q,
			!flood.suspend
				&& flood.wait == 11000
				&& governor.multiplier(Cli::RequestClass::Page) == 2.0,
			u"wait=%1 multiplier=%2"_q
				.arg(flood.wait)
				.arg(governor.multiplier(Cli::RequestClass::Page)),
		});
		const auto paced = governor.planAcquire(
			Cli::RequestClass::Page,
			t0,
			0.0);
		const auto pacedMax = governor.planAcquire(
			Cli::RequestClass::Page,
			t0,
			0.999);
		rows.push_back({
			u"governor: the doubled interval scales both bounds"_q,
			paced.delay == 2000 && pacedMax.delay == 3998,
			u"min=%1 max=%2"_q.arg(paced.delay).arg(pacedMax.delay),
		});
		auto lastFlood = Cli::FloodPlan();
		for (auto i = 0; i < 5; ++i) {
			lastFlood = governor.onFlood(Cli::RequestClass::Page, 1, t0, 0.0);
		}
		const auto capped = governor.planAcquire(
			Cli::RequestClass::Page,
			t0,
			0.999);
		rows.push_back({
			u"governor: repeated floods saturate the interval at 60s"_q,
			governor.multiplier(Cli::RequestClass::Page) == 60.0
				&& capped.delay == 60000,
			u"multiplier=%1 delay=%2 floodwait=%3"_q
				.arg(governor.multiplier(Cli::RequestClass::Page))
				.arg(capped.delay)
				.arg(lastFlood.wait),
		});
		for (auto i = 0; i < 50; ++i) {
			governor.onSuccess(Cli::RequestClass::Page);
		}
		const auto multiplier = governor.multiplier(
			Cli::RequestClass::Page);
		rows.push_back({
			u"governor: 50 successes back the multiplier off by 20%"_q,
			multiplier > 47.9 && multiplier < 48.1,
			QString::number(multiplier),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Normal);
		for (auto i = 0; i < 50; ++i) {
			governor.onSuccess(Cli::RequestClass::File);
		}
		rows.push_back({
			u"governor: the multiplier never drops below 1.0"_q,
			governor.multiplier(Cli::RequestClass::File) == 1.0,
			QString::number(governor.multiplier(Cli::RequestClass::File)),
		});
		const auto below = governor.onFlood(
			Cli::RequestClass::Page,
			900,
			t0,
			0.0);
		const auto above = governor.onFlood(
			Cli::RequestClass::Page,
			901,
			t0,
			0.0);
		rows.push_back({
			u"governor: normal profile suspends only past 900s"_q,
			!below.suspend
				&& above.suspend
				&& above.resumeNotBefore == t0 + 901000,
			u"below=%1 above=%2 resume=%3"_q
				.arg(below.suspend ? 1 : 0)
				.arg(above.suspend ? 1 : 0)
				.arg(above.resumeNotBefore),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		const auto threshold = Cli::RateGovernor::SuspendThreshold(
			Cli::RiskProfile::Safe);
		const auto at = governor.onFlood(
			Cli::RequestClass::File,
			int(threshold / 1000),
			t0,
			0.0);
		const auto past = governor.onFlood(
			Cli::RequestClass::File,
			int(threshold / 1000) + 1,
			t0,
			0.0);
		rows.push_back({
			u"governor: safe profile suspends past 300s, not at it"_q,
			!at.suspend
				&& past.suspend
				&& past.resumeNotBefore
					== t0 + threshold + 1000,
			u"at=%1 past=%2 resume=%3"_q
				.arg(at.suspend ? 1 : 0)
				.arg(past.suspend ? 1 : 0)
				.arg(past.resumeNotBefore),
		});
	}
	{
		auto fast = Cli::RateGovernor(Cli::RiskProfile::Fast);
		const auto flood = fast.onFlood(
			Cli::RequestClass::File,
			3600,
			t0,
			0.0);
		rows.push_back({
			u"governor: fast profile tolerates a one-hour flood"_q,
			!flood.suspend && flood.wait == 3601000,
			u"suspend=%1 wait=%2"_q
				.arg(flood.suspend ? 1 : 0)
				.arg(flood.wait),
		});
	}
}

void AppendGovernorGuardRows(std::vector<Row> &rows) {
	const auto t0 = crl::time(1000000);
	const auto kDay = crl::time(86400000);
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		governor.seedBudget(499, (int64(20) << 30) - 2, t0);
		const auto before = governor.budgetExceeded(t0);
		governor.recordFileDone(1, t0);
		const auto after = governor.budgetExceeded(t0);
		rows.push_back({
			u"governor: safe budget trips at the 500th file in 24h"_q,
			!before && after,
			u"files=%1 before=%2 after=%3"_q
				.arg(governor.filesWithin24h(t0))
				.arg(before ? 1 : 0)
				.arg(after ? 1 : 0),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		governor.seedBudget(0, int64(20) << 30, t0);
		rows.push_back({
			u"governor: safe budget also trips on 20GB alone"_q,
			governor.budgetExceeded(t0),
			u"bytes=%1"_q.arg(governor.bytesWithin24h(t0)),
		});
		governor.recordFileDone(0, t0 - kDay - 1);
		rows.push_back({
			u"governor: day-old events drop out of the window"_q,
			governor.filesWithin24h(t0) == 0
				&& governor.bytesWithin24h(t0) == (int64(20) << 30),
			u"files=%1 bytes=%2"_q
				.arg(governor.filesWithin24h(t0))
				.arg(governor.bytesWithin24h(t0)),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Fast);
		governor.seedBudget(1000000000, int64(1) << 60, t0);
		rows.push_back({
			u"governor: fast profile carries no budget"_q,
			!governor.budgetExceeded(t0),
			u"files=%1"_q.arg(governor.filesWithin24h(t0)),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		governor.noteFileStarted(t0);
		const auto inside = governor.checkStall(t0 + 120000);
		const auto first = governor.checkStall(t0 + 120001);
		const auto second = governor.checkStall(t0 + 240002);
		const auto third = governor.checkStall(t0 + 360003);
		governor.noteFileFinished();
		const auto idle = governor.checkStall(t0 + kDay);
		rows.push_back({
			u"governor: watchdog retries twice then stops the job"_q,
			inside == Cli::StallVerdict::Progressing
				&& first == Cli::StallVerdict::RetryFile
				&& second == Cli::StallVerdict::RetryFile
				&& third == Cli::StallVerdict::StopJob
				&& idle == Cli::StallVerdict::Progressing
				&& governor.stallCount() == 3,
			u"inside=%1 stalls=%2 idle=%3"_q
				.arg(int(inside))
				.arg(governor.stallCount())
				.arg(int(idle)),
		});
		governor.noteFileProgress(t0 + 400000);
		const auto resumed = governor.checkStall(t0 + 400001);
		rows.push_back({
			u"governor: progress resets the stall clock"_q,
			resumed == Cli::StallVerdict::Progressing,
			u"verdict=%1"_q.arg(int(resumed)),
		});
	}
	{
		auto governor = Cli::RateGovernor(Cli::RiskProfile::Safe);
		governor.notePremiumFlood();
		for (auto i = 0; i < 3; ++i) {
			governor.noteUnclassifiedError();
		}
		const auto streak = governor.unclassifiedStreak();
		governor.noteClassifiedError();
		rows.push_back({
			u"governor: premium flood forces single file, classified "
			"error clears the streak"_q,
			governor.forceSingleFile()
				&& streak == 3
				&& governor.unclassifiedStreak() == 0,
			u"single=%1 streak=%2 reset=%3"_q
				.arg(governor.forceSingleFile() ? 1 : 0)
				.arg(streak)
				.arg(governor.unclassifiedStreak()),
		});
	}
}

void AppendErrorRows(std::vector<Row> &rows) {
	static const struct {
		int32 code;
		QString type;
		Cli::ErrorAction action;
		int seconds = 0;
		int exitCode = 0;
	} kCases[] = {
		{ 420, u"FLOOD_WAIT_27"_q,
			Cli::ErrorAction::FloodWait, 27 },
		{ 420, u"FLOOD_PREMIUM_WAIT_9"_q,
			Cli::ErrorAction::PremiumFlood, 9 },
		{ 420, u"TAKEOUT_INIT_DELAY_42"_q,
			Cli::ErrorAction::StopCooldown, 42, Cli::Exit::kRiskStop },
		{ 400, u"FROZEN_METHOD_INVALID"_q,
			Cli::ErrorAction::StopCooldown, 0, Cli::Exit::kRiskStop },
		{ 420, u"PEER_FLOOD"_q,
			Cli::ErrorAction::StopCooldown, 0, Cli::Exit::kRiskStop },
		{ 401, u"AUTH_KEY_UNREGISTERED"_q,
			Cli::ErrorAction::StopAuth, 0, Cli::Exit::kAuthError },
		{ 401, u"SESSION_REVOKED"_q,
			Cli::ErrorAction::StopAuth, 0, Cli::Exit::kAuthError },
		{ 403, u"USER_DEACTIVATED"_q,
			Cli::ErrorAction::StopAuth, 0, Cli::Exit::kAuthError },
		{ 403, u"USER_DEACTIVATED_BAN"_q,
			Cli::ErrorAction::StopAuth, 0, Cli::Exit::kAuthError },
		{ 400, u"CHANNEL_PRIVATE"_q, Cli::ErrorAction::SkipPeer },
		{ 400, u"CHANNEL_INVALID"_q, Cli::ErrorAction::SkipPeer },
		{ 400, u"CHAT_FORBIDDEN"_q, Cli::ErrorAction::SkipPeer },
		{ 400, u"USERNAME_NOT_OCCUPIED"_q,
			Cli::ErrorAction::SkipPeerCached },
		{ 400, u"USERNAME_INVALID"_q,
			Cli::ErrorAction::SkipPeerCached },
		{ 400, u"MSG_ID_INVALID"_q, Cli::ErrorAction::SkipItem },
		{ 400, u"MESSAGE_ID_INVALID"_q, Cli::ErrorAction::SkipItem },
		{ 400, u"FILE_REFERENCE_EXPIRED"_q,
			Cli::ErrorAction::FileReference },
		{ 500, u"INTERNAL_SERVER_ERROR"_q,
			Cli::ErrorAction::TransportRetry },
		{ -32000, QString(), Cli::ErrorAction::TransportRetry },
		{ 400, u"SOME_NEW_ERROR"_q,
			Cli::ErrorAction::Unknown, 0, Cli::Exit::kPartialFailure },
	};
	for (const auto &row : kCases) {
		const auto verdict = Cli::ClassifyError(row.code, row.type);
		rows.push_back({
			u"cli error %1 '%2'"_q.arg(row.code).arg(row.type),
			verdict.action == row.action
				&& verdict.seconds == row.seconds
				&& verdict.exitCode == row.exitCode,
			u"action=%1 seconds=%2 exit=%3"_q
				.arg(int(verdict.action))
				.arg(verdict.seconds)
				.arg(verdict.exitCode),
		});
	}
}

} // namespace

void AppendFilterRows(std::vector<Row> &rows) {
	const auto date = QDateTime(QDate(2026, 2, 10), QTime(12, 0));
	static const struct {
		QString what;
		Cli::EnumerateFilter filter;
		int64 msgId = 100;
		QDateTime date;
		int64 size = 0;
		bool expected = true;
	} kCases[] = {
		{ u"open filter accepts"_q, {}, 100, date, 0, true },
		{ u"from-id rejects lower"_q, { .fromId = 200 }, 100, date, 0, false },
		{ u"from-id accepts equal"_q, { .fromId = 100 }, 100, date, 0, true },
		{ u"to-id rejects higher"_q, { .toId = 50 }, 100, date, 0, false },
		{ u"range accepts inside"_q, { .fromId = 50, .toId = 150 },
			100, date, 0, true },
		{ u"since rejects earlier"_q,
			{ .since = QDate(2026, 2, 11) }, 100, date, 0, false },
		{ u"since accepts same day"_q,
			{ .since = QDate(2026, 2, 10) }, 100, date, 0, true },
		{ u"until rejects later"_q,
			{ .until = QDate(2026, 2, 9) }, 100, date, 0, false },
		{ u"min-size rejects smaller"_q, { .minSize = 1000 },
			100, date, 500, false },
		{ u"min-size accepts equal"_q, { .minSize = 1000 },
			100, date, 1000, true },
		{ u"max-size rejects larger"_q, { .maxSize = 1000 },
			100, date, 2000, false },
		{ u"unknown size skips size filter"_q, { .minSize = 1000 },
			100, date, 0, true },
	};
	for (const auto &row : kCases) {
		const auto got = row.filter.passes(row.msgId, row.date, row.size);
		rows.push_back({
			u"cli filter %1"_q.arg(row.what),
			got == row.expected,
			u"expected %1 got %2"_q.arg(row.expected).arg(got),
		});
	}
}

void AppendSourceMapRows(std::vector<Row> &rows) {
	using Type = Storage::SharedMediaType;
	static const struct {
		Cli::MediaKind kind;
		Type type;
	} kMap[] = {
		{ Cli::MediaKind::Video, Type::Video },
		{ Cli::MediaKind::Photo, Type::Photo },
		{ Cli::MediaKind::PhotoVideo, Type::PhotoVideo },
		{ Cli::MediaKind::Document, Type::File },
		{ Cli::MediaKind::Audio, Type::MusicFile },
		{ Cli::MediaKind::Voice, Type::VoiceFile },
		{ Cli::MediaKind::Round, Type::RoundFile },
		{ Cli::MediaKind::Gif, Type::GIF },
	};
	for (const auto &row : kMap) {
		const auto got = Cli::SharedMediaTypeForKind(row.kind);
		rows.push_back({
			u"cli shared media type for kind %1"_q.arg(int(row.kind)),
			got == row.type,
			u"expected %1 got %2"_q.arg(int(row.type)).arg(int(got)),
		});
	}
	const auto all = Cli::SharedMediaTypeForKind(Cli::MediaKind::All);
	rows.push_back({
		u"cli shared media type 'all' means history scan"_q,
		all == Type::kCount,
		u"got %1"_q.arg(int(all)),
	});
	const auto open = Cli::InitialEnumerateOffset(0);
	rows.push_back({
		u"cli initial offset without --to-id is near max"_q,
		open > 0 && open != 1,
		u"got %1"_q.arg(open),
	});
	rows.push_back({
		u"cli initial offset with --to-id is to+1"_q,
		Cli::InitialEnumerateOffset(250) == 251,
		u"got %1"_q.arg(Cli::InitialEnumerateOffset(250)),
	});
}

void AppendJobStoreRows(std::vector<Row> &rows) {
	auto store = Cli::JobStore();
	rows.push_back({
		u"job store opens and synchronizes its schema"_q,
		store.ok(),
		store.ok() ? u"open"_q : u"failed"_q,
	});
	if (!store.ok()) {
		return;
	}
	const auto jobId = store.createJob(
		Cli::JobKind::Channel,
		42,
		u"test-params"_q,
		crl::time(1000));
	rows.push_back({
		u"job store creates a job"_q,
		jobId > 0,
		u"id=%1"_q.arg(jobId),
	});
	if (!jobId) {
		return;
	}
	store.setJobCursor(jobId, 321, crl::time(2000));
	store.setJobState(
		jobId,
		Cli::JobState::Cooldown,
		crl::time(5000),
		crl::time(3000));
	const auto job = store.job(jobId);
	rows.push_back({
		u"job store round-trips job fields"_q,
		job
			&& job->kind == Cli::JobKind::Channel
			&& job->peerId == 42
			&& job->params == u"test-params"_q
			&& job->cursorOffsetId == 321
			&& job->state == Cli::JobState::Cooldown
			&& job->resumeNotBefore == 5000
			&& job->updatedAt == 3000,
		job
			? u"cursor=%1 state=%2 updated=%3"_q
				.arg(job->cursorOffsetId)
				.arg(int(job->state))
				.arg(job->updatedAt)
			: u"missing"_q,
	});

	const auto peerId = uint64(9000000000000000ULL);
	const auto msgId = 100000 + jobId;
	const auto mediaId = 200000 + jobId;
	auto item = Cli::ItemRecord();
	item.jobId = jobId;
	item.peerId = peerId;
	item.msgId = msgId;
	item.mediaKind = u"document"_q;
	item.mediaId = mediaId;
	item.size = 4096;
	store.addItem(item);
	const auto added = store.item(peerId, msgId, mediaId);
	rows.push_back({
		u"job store adds and reads an item"_q,
		added
			&& added->jobId == jobId
			&& added->state == Cli::ItemState::Pending
			&& added->size == 4096,
		added
			? u"state=%1 size=%2"_q.arg(int(added->state)).arg(added->size)
			: u"missing"_q,
	});
	store.setItemState(
		jobId,
		peerId,
		msgId,
		mediaId,
		Cli::ItemState::Done,
		u"done.bin"_q);
	const auto done = store.item(peerId, msgId, mediaId);
	rows.push_back({
		u"job store updates item state and path"_q,
		done
			&& done->state == Cli::ItemState::Done
			&& done->path == u"done.bin"_q,
		done
			? u"state=%1 path=%2"_q.arg(int(done->state)).arg(done->path)
			: u"missing"_q,
	});

	const auto accountId = uint64(9100000000000000ULL + jobId);
	const auto now = crl::time(10LL * 86400000LL);
	store.recordBudget(accountId, 2, 2048, now);
	const auto budget = store.budgetWithin24h(accountId, now + 1000);
	rows.push_back({
		u"job store records and reads the 24h budget"_q,
		budget.first == 2 && budget.second == 2048,
		u"files=%1 bytes=%2"_q.arg(budget.first).arg(budget.second),
	});

	store.forgetJob(jobId);
	rows.push_back({
		u"job store forgets jobs and items"_q,
		!store.job(jobId) && store.items(jobId).empty(),
		u""_q,
	});
}

void AppendBatchParamRows(std::vector<Row> &rows) {
	auto peer = Cli::PeerTarget{
		.username = u"somechannel"_q,
		.channelId = 0,
	};
	auto download = Cli::DownloadOptions();
	download.mediaKind = Cli::MediaKind::Photo;
	download.fromId = 10;
	download.toId = 250;
	download.since = QDate(2026, 1, 1);
	download.until = QDate(2026, 2, 1);
	download.limit = 500;
	download.minSize = 1024;
	download.maxSize = 1024 * 1024;
	download.parallel = 2;
	download.outDir = u"D:/tg"_q;
	download.nameTemplate = u"{peer}/{msg_id}"_q;
	download.writeMeta = true;
	const auto json = Cli::SerializeBatchParams(peer, 7, download);
	auto roundPeer = Cli::PeerTarget();
	auto roundTopic = int64(0);
	auto roundDownload = Cli::DownloadOptions();
	const auto parsed = Cli::ParseBatchParams(
		json,
		roundPeer,
		roundTopic,
		roundDownload);
	const auto same = parsed
		&& roundPeer.username == peer.username
		&& roundPeer.channelId == peer.channelId
		&& roundTopic == 7
		&& roundDownload.mediaKind == download.mediaKind
		&& roundDownload.fromId == download.fromId
		&& roundDownload.toId == download.toId
		&& roundDownload.since == download.since
		&& roundDownload.until == download.until
		&& roundDownload.limit == download.limit
		&& roundDownload.minSize == download.minSize
		&& roundDownload.maxSize == download.maxSize
		&& roundDownload.parallel == download.parallel
		&& roundDownload.outDir == download.outDir
		&& roundDownload.nameTemplate == download.nameTemplate
		&& roundDownload.writeMeta == download.writeMeta;
	rows.push_back({
		u"cli batch params round-trip"_q,
		same,
		u"json: %1"_q.arg(json),
	});
	auto brokenPeer = Cli::PeerTarget();
	auto brokenTopic = int64(0);
	auto brokenDownload = Cli::DownloadOptions();
	rows.push_back({
		u"cli batch params reject garbage"_q,
		!Cli::ParseBatchParams(
			u"not json"_q,
			brokenPeer,
			brokenTopic,
			brokenDownload),
		u""_q,
	});
	rows.push_back({
		u"cli batch params reject empty peer"_q,
		!Cli::ParseBatchParams(
			u"{}"_q,
			brokenPeer,
			brokenTopic,
			brokenDownload),
		u""_q,
	});
}

void AppendCliUnitTests(not_null<Runner*> runner) {
	struct State {
		std::vector<Row> links;
		std::vector<Row> options;
		std::vector<Row> naming;
		std::vector<Row> pacing;
		std::vector<Row> adapt;
		std::vector<Row> guards;
		std::vector<Row> errors;
		std::vector<Row> filters;
		std::vector<Row> batch;
		std::vector<Row> jobStore;
	};
	// Leaked on purpose, the way the harness's other self-tests leak theirs:
	// the stages outlive this call. The State holds only QStrings and PODs.
	const auto state = new State();

	const auto addPack = [=](
			const QString &name,
			Fn<void(std::vector<Row> &)> gather,
			std::vector<Row> State::*member) {
		runner->add({
			.name = name,
			.run = [=] {
				gather(state->*member);
			},
			.then = [=] {
				for (const auto &row : state->*member) {
					Check(row.ok, row.what, row.details);
				}
			},
		});
	};

	addPack(
		u"cli unit: download link and peer target tables"_q,
		[](std::vector<Row> &rows) {
			AppendLinkRows(rows);
			AppendPeerRows(rows);
		},
		&State::links);
	addPack(
		u"cli unit: option surface and --type map"_q,
		&AppendOptionRows,
		&State::options);
	addPack(
		u"cli unit: name template, cleaning and dedup"_q,
		&AppendNamingRows,
		&State::naming);
	addPack(
		u"cli unit: governor pacing and hourly cap"_q,
		&AppendGovernorPacingRows,
		&State::pacing);
	addPack(
		u"cli unit: governor AIMD, flood suspend and cooldown"_q,
		&AppendGovernorAdaptRows,
		&State::adapt);
	addPack(
		u"cli unit: governor budget, watchdog and streaks"_q,
		&AppendGovernorGuardRows,
		&State::guards);
	addPack(
		u"cli unit: error classification table"_q,
		&AppendErrorRows,
		&State::errors);
	addPack(
		u"cli unit: enumerate filter, source map and offsets"_q,
		[](std::vector<Row> &rows) {
			AppendFilterRows(rows);
			AppendSourceMapRows(rows);
		},
		&State::filters);
	addPack(
		u"cli unit: batch job params round-trip"_q,
		&AppendBatchParamRows,
		&State::batch);
	addPack(
		u"cli unit: job store schema and CRUD"_q,
		&AppendJobStoreRows,
		&State::jobStore);
}

} // namespace Test

#endif // _DEBUG
