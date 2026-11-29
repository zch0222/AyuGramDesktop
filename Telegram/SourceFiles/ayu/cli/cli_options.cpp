// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_options.h"

#include "ayu/cli/cli_naming.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/qthelp_regex.h"

#include <limits>

namespace Cli {
namespace {

const base::flat_set<QString> &GlobalFlags() {
	static const auto result = base::flat_set<QString>{
		u"--json"_q,
		u"--passcode-stdin"_q,
		u"--dry-run"_q,
		u"--ignore-cooldown"_q,
		u"--i-know"_q,
		u"--attach"_q,
		u"--test-dc"_q,
	};
	return result;
}

const base::flat_set<QString> &GlobalValues() {
	static const auto result = base::flat_set<QString>{
		u"--profile"_q,
		u"--proxy"_q,
	};
	return result;
}

[[nodiscard]] bool ValidProxyLink(const QString &link) {
	return link.startsWith(u"tg://socks?"_q)
		|| link.startsWith(u"tg://proxy?"_q);
}

struct Cursor {
	const QStringList &args;
	int index = 0;
	QStringList positionals;
	QString error;

	[[nodiscard]] bool done() const {
		return index >= args.size();
	}
	[[nodiscard]] QString take() {
		return done() ? QString() : args[index++];
	}
};

bool ApplyFlag(
		ParsedOptions &result,
		const QString &name) {
	auto &o = result.options;
	if (name == u"--json"_q) {
		o.json = true;
	} else if (name == u"--passcode-stdin"_q) {
		o.passcodeStdin = true;
	} else if (name == u"--dry-run"_q) {
		o.dryRun = true;
	} else if (name == u"--ignore-cooldown"_q) {
		o.ignoreCooldown = true;
	} else if (name == u"--i-know"_q) {
		o.iKnow = true;
	} else if (name == u"--attach"_q) {
		o.attach = true;
	} else if (name == u"--test-dc"_q) {
		o.testDc = true;
	} else {
		return false;
	}
	return true;
}

bool ApplyGlobal(
		ParsedOptions &result,
		const QString &name,
		const QString &value) {
	auto &o = result.options;
	if (name == u"--profile"_q) {
		if (!RiskProfileForName(value, o.profile)) {
			result.error = u"invalid --profile value '%1'"_q.arg(value);
			return true;
		}
	} else if (name == u"--proxy"_q) {
		if (!ValidProxyLink(value)) {
			result.error = u"--proxy expects a tg://socks or tg://proxy link"_q;
			return true;
		}
		o.proxy = value;
	} else {
		return false;
	}
	return true;
}

[[nodiscard]] bool ParsePositiveInt(
		const QString &value,
		int64 &result) {
	auto ok = false;
	const auto parsed = value.toLongLong(&ok);
	if (ok && parsed > 0) {
		result = parsed;
		return true;
	}
	return false;
}

[[nodiscard]] bool ParseDate(
		const QString &value,
		QDate &result) {
	const auto valid = !!qthelp::regex_match(
		u"^\\d{4}-\\d{2}-\\d{2}$"_q,
		value,
		{});
	const auto parsed = valid
		? QDate::fromString(value, u"yyyy-MM-dd"_q)
		: QDate();
	if (parsed.isValid()) {
		result = parsed;
		return true;
	}
	return false;
}

void ParseLogin(Cursor &cursor, ParsedOptions &result) {
	static const auto kValues = base::flat_set<QString>{
		u"--timeout"_q,
		u"--qr"_q,
	};
	auto &login = result.options.login;
	while (!cursor.done()) {
		const auto token = cursor.take();
		if (!token.startsWith(u"--"_q)) {
			cursor.error = u"unexpected argument '%1'"_q.arg(token);
			return;
		}
		const auto eq = token.indexOf(u'=');
		const auto name = (eq < 0) ? token : token.left(eq);
		const auto inlineValue = (eq < 0) ? QString() : token.mid(eq + 1);
		if (GlobalFlags().contains(name)) {
			ApplyFlag(result, name);
		} else if (name == u"--add-account"_q) {
			login.addAccount = true;
		} else if (name == u"--password-stdin"_q) {
			login.passwordStdin = true;
		} else if (name == u"--print-qr-link"_q) {
			login.printQrLink = true;
		} else if (!kValues.contains(name) && !GlobalValues().contains(name)) {
			cursor.error = u"unknown option '%1'"_q.arg(name);
			return;
		} else {
			const auto value = !inlineValue.isEmpty()
				? inlineValue
				: cursor.take();
			if (value.isEmpty()) {
				cursor.error = name + u" requires a value"_q;
				return;
			}
			if (name == u"--timeout"_q) {
				auto seconds = int64(0);
				if (!ParsePositiveInt(value, seconds)
					|| seconds > 3600) {
					cursor.error = u"invalid --timeout '%1'"_q.arg(value);
					return;
				}
				login.timeoutSeconds = int(seconds);
			} else if (name == u"--qr"_q) {
				if (value == u"ansi"_q) {
					login.qrMode = QrMode::Ansi;
				} else if (value == u"utf8"_q) {
					login.qrMode = QrMode::Utf8;
				} else if (value == u"ascii"_q) {
					login.qrMode = QrMode::Ascii;
				} else if (value == u"png"_q) {
					login.qrMode = QrMode::PngFile;
					login.qrFile = cursor.take();
					if (login.qrFile.isEmpty()) {
						cursor.error = u"--qr png requires a file"_q;
						return;
					}
				} else {
					cursor.error = u"invalid --qr mode '%1'"_q.arg(value);
					return;
				}
			} else if (ApplyGlobal(result, name, value)
				&& !result.error.isEmpty()) {
				cursor.error = result.error;
				return;
			}
		}
	}
}

void ParseDownload(Cursor &cursor, ParsedOptions &result, Command kind) {
	static const auto kValues = base::flat_set<QString>{
		u"--from-file"_q,
		u"--out"_q,
		u"--name"_q,
		u"--type"_q,
		u"--engine"_q,
		u"--from-id"_q,
		u"--to-id"_q,
		u"--since"_q,
		u"--until"_q,
		u"--limit"_q,
		u"--min-size"_q,
		u"--max-size"_q,
		u"--parallel"_q,
	};
	auto &d = result.options.download;
	while (!cursor.done()) {
		const auto token = cursor.take();
		if (!token.startsWith(u"--"_q)) {
			cursor.positionals.push_back(token);
			continue;
		}
		const auto eq = token.indexOf(u'=');
		const auto name = (eq < 0) ? token : token.left(eq);
		const auto inlineValue = (eq < 0) ? QString() : token.mid(eq + 1);
		if (GlobalFlags().contains(name)) {
			ApplyFlag(result, name);
			continue;
		} else if (name == u"--single"_q) {
			d.single = true;
			continue;
		} else if (name == u"--write-meta"_q) {
			d.writeMeta = true;
			continue;
		} else if (name == u"--resume"_q) {
			d.resume = true;
			continue;
		} else if (!kValues.contains(name) && !GlobalValues().contains(name)) {
			cursor.error = u"unknown option '%1'"_q.arg(name);
			return;
		}
		const auto value = !inlineValue.isEmpty()
			? inlineValue
			: cursor.take();
		if (value.isEmpty()) {
			cursor.error = name + u" requires a value"_q;
			return;
		}
		if (name == u"--from-file"_q) {
			d.fromFile = value;
		} else if (name == u"--out"_q) {
			d.outDir = value;
		} else if (name == u"--name"_q) {
			const auto error = ValidateNameTemplate(value);
			if (!error.isEmpty()) {
				cursor.error = u"invalid --name template: %1"_q.arg(error);
				return;
			}
			d.nameTemplate = value;
		} else if (name == u"--type"_q) {
			const auto kind = MediaKindForName(value);
			if (!kind) {
				cursor.error = u"invalid --type '%1'"_q.arg(value);
				return;
			}
			d.mediaKind = *kind;
		} else if (name == u"--engine"_q) {
			if (value == u"direct"_q) {
				d.engine = Engine::Direct;
			} else if (value == u"takeout"_q) {
				d.engine = Engine::Takeout;
			} else {
				cursor.error = u"invalid --engine '%1'"_q.arg(value);
				return;
			}
		} else if (name == u"--from-id"_q) {
			if (!ParsePositiveInt(value, d.fromId)) {
				cursor.error = u"invalid --from-id '%1'"_q.arg(value);
				return;
			}
		} else if (name == u"--to-id"_q) {
			if (!ParsePositiveInt(value, d.toId)) {
				cursor.error = u"invalid --to-id '%1'"_q.arg(value);
				return;
			}
		} else if (name == u"--since"_q) {
			if (!ParseDate(value, d.since)) {
				cursor.error = u"invalid --since '%1'"_q.arg(value);
				return;
			}
		} else if (name == u"--until"_q) {
			if (!ParseDate(value, d.until)) {
				cursor.error = u"invalid --until '%1'"_q.arg(value);
				return;
			}
		} else if (name == u"--limit"_q) {
			auto limit = int64(0);
			if (!ParsePositiveInt(value, limit)
				|| limit > std::numeric_limits<int>::max()) {
				cursor.error = u"invalid --limit '%1'"_q.arg(value);
				return;
			}
			d.limit = int(limit);
		} else if (name == u"--min-size"_q) {
			const auto size = ParseSizeLimit(value);
			if (!size) {
				cursor.error = u"invalid --min-size '%1'"_q.arg(value);
				return;
			}
			d.minSize = *size;
		} else if (name == u"--max-size"_q) {
			const auto size = ParseSizeLimit(value);
			if (!size) {
				cursor.error = u"invalid --max-size '%1'"_q.arg(value);
				return;
			}
			d.maxSize = *size;
		} else if (name == u"--parallel"_q) {
			auto parallel = int64(0);
			if (!ParsePositiveInt(value, parallel)
				|| parallel > 3) {
				cursor.error = u"--parallel must be in 1..3"_q;
				return;
			}
			d.parallel = int(parallel);
		} else if (ApplyGlobal(result, name, value)
			&& !result.error.isEmpty()) {
			cursor.error = result.error;
			return;
		}
	}
	if (kind == Command::DownloadLink) {
		d.links = cursor.positionals;
		if (d.links.isEmpty() && d.fromFile.isEmpty()) {
			cursor.error = u"download link requires at least one url or "
				"--from-file"_q;
		}
	} else if (kind == Command::DownloadChannel) {
		if (cursor.positionals.size() != 1) {
			cursor.error = u"download channel requires exactly one peer "
				"target"_q;
		} else {
			d.peer = cursor.positionals.front();
		}
	} else {
		if (cursor.positionals.size() != 2) {
			cursor.error = u"download range requires exactly two links"_q;
		} else {
			d.links = cursor.positionals;
		}
	}
	if (d.fromId && d.toId && d.toId < d.fromId) {
		cursor.error = u"--to-id must not be smaller than --from-id"_q;
	}
}

} // namespace

std::optional<MediaKind> MediaKindForName(const QString &name) {
	static const auto kMap = base::flat_map<QString, MediaKind>{
		{ u"video"_q, MediaKind::Video },
		{ u"photo"_q, MediaKind::Photo },
		{ u"photo-video"_q, MediaKind::PhotoVideo },
		{ u"document"_q, MediaKind::Document },
		{ u"audio"_q, MediaKind::Audio },
		{ u"voice"_q, MediaKind::Voice },
		{ u"round"_q, MediaKind::Round },
		{ u"gif"_q, MediaKind::Gif },
		{ u"all"_q, MediaKind::All },
	};
	const auto i = kMap.find(name);
	return (i == kMap.end()) ? std::nullopt : std::make_optional(i->second);
}

std::optional<int64> ParseSizeLimit(const QString &text) {
	const auto match = qthelp::regex_match(
		u"^(\\d+)([KMGkmg])?B?$"_q,
		text,
		{});
	if (!match) {
		return std::nullopt;
	}
	const auto value = match->captured(1).toLongLong();
	const auto suffix = match->captured(2).toUpper();
	const auto shift = (suffix == u"K"_q) ? 10
		: (suffix == u"M"_q) ? 20
		: (suffix == u"G"_q) ? 30
		: 0;
	return std::make_optional(value << shift);
}

ParsedOptions ParseOptions(const QStringList &args) {
	auto result = ParsedOptions();
	if (args.isEmpty()) {
		result.error = u"command required"_q;
		return result;
	}
	const auto word = args.first();
	if (word == u"help"_q || word == u"--help"_q || word == u"-h"_q) {
		result.options.command = Command::Help;
		return result;
	}
	auto cursor = Cursor{ args, 1, {}, {} };
	if (word == u"login"_q) {
		result.options.command = Command::Login;
		ParseLogin(cursor, result);
	} else if (word == u"logout"_q || word == u"status"_q) {
		result.options.command = (word == u"logout"_q)
			? Command::Logout
			: Command::Status;
		while (!cursor.done()) {
			const auto token = cursor.take();
			const auto eq = token.indexOf(u'=');
			const auto name = (eq < 0) ? token : token.left(eq);
			const auto inlineValue = (eq < 0)
				? QString()
				: token.mid(eq + 1);
			if (GlobalFlags().contains(name)) {
				ApplyFlag(result, name);
			} else if (GlobalValues().contains(name)) {
				const auto value = !inlineValue.isEmpty()
					? inlineValue
					: cursor.take();
				if (value.isEmpty()) {
					cursor.error = name + u" requires a value"_q;
					return result;
				}
				ApplyGlobal(result, name, value);
				if (!result.error.isEmpty()) {
					cursor.error = result.error;
					return result;
				}
			} else {
				cursor.error = u"unknown option '%1'"_q.arg(name);
				return result;
			}
		}
	} else if (word == u"download"_q) {
		const auto sub = cursor.take();
		if (sub == u"link"_q) {
			result.options.command = Command::DownloadLink;
		} else if (sub == u"channel"_q) {
			result.options.command = Command::DownloadChannel;
		} else if (sub == u"range"_q) {
			result.options.command = Command::DownloadRange;
		} else {
			result.error = u"download expects link, channel or range"_q;
			return result;
		}
		ParseDownload(cursor, result, result.options.command);
	} else if (word == u"jobs"_q) {
		const auto sub = cursor.take();
		if (sub == u"list"_q) {
			result.options.command = Command::JobsList;
		} else if (sub == u"resume"_q || sub == u"forget"_q) {
			result.options.command = (sub == u"resume"_q)
				? Command::JobsResume
				: Command::JobsForget;
			auto id = int64(0);
			if (!ParsePositiveInt(cursor.take(), id)) {
				result.error = u"jobs %1 requires a numeric job id"_q
					.arg(sub);
				return result;
			}
			result.options.jobId = id;
			if (!cursor.done()) {
				result.error = u"jobs %1 takes no more arguments"_q.arg(sub);
				return result;
			}
		} else {
			result.error = u"jobs expects list, resume or forget"_q;
			return result;
		}
	} else {
		result.error = u"unknown command '%1'"_q.arg(word);
		return result;
	}
	if (!cursor.error.isEmpty()) {
		result.error = cursor.error;
	}
	return result;
}

} // namespace Cli
