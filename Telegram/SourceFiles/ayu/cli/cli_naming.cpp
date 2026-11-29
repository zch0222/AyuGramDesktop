// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_naming.h"

#include "base/base_file_utilities.h"
#include "base/flat_set.h"

namespace Cli {
namespace {

constexpr auto kMaxDedupAttempts = 9999;

const base::flat_set<QString> &KnownVariables() {
	static const auto result = base::flat_set<QString>{
		u"peer"_q,
		u"peer_id"_q,
		u"msg_id"_q,
		u"date"_q,
		u"group_id"_q,
		u"filename"_q,
		u"ext"_q,
		u"doc_id"_q,
		u"dc"_q,
	};
	return result;
}

[[nodiscard]] QString VariableValue(
		const QString &name,
		const QString &argument,
		const NameVars &vars) {
	if (name == u"peer"_q) {
		return vars.peer;
	} else if (name == u"peer_id"_q) {
		return vars.peerId ? QString::number(vars.peerId) : QString();
	} else if (name == u"msg_id"_q) {
		return vars.msgId ? QString::number(vars.msgId) : QString();
	} else if (name == u"group_id"_q) {
		return vars.groupId ? QString::number(vars.groupId) : QString();
	} else if (name == u"filename"_q) {
		return vars.filename;
	} else if (name == u"ext"_q) {
		return vars.extension.isEmpty()
			? QString()
			: (u"."_q + vars.extension);
	} else if (name == u"doc_id"_q) {
		return vars.docId ? QString::number(vars.docId) : QString();
	} else if (name == u"dc"_q) {
		return vars.dc ? QString::number(vars.dc) : QString();
	} else if (name == u"date"_q) {
		return (vars.date.isValid() && !argument.isEmpty())
			? vars.date.toString(argument)
			: QString();
	}
	return QString();
}

} // namespace

QString ValidateNameTemplate(const QString &templ) {
	auto i = int(0);
	while (i < templ.size()) {
		const auto ch = templ[i];
		if (ch == u'{') {
			if (i + 1 < templ.size() && templ[i + 1] == u'{') {
				i += 2;
				continue;
			}
			const auto close = templ.indexOf(u'}', i + 1);
			if (close < 0) {
				return u"unclosed '{' at position %1"_q.arg(i);
			}
			const auto body = templ.mid(i + 1, close - i - 1);
			const auto colon = body.indexOf(u':');
			const auto name = (colon < 0) ? body : body.left(colon);
			if (name.isEmpty()) {
				return u"empty variable at position %1"_q.arg(i);
			} else if (!KnownVariables().contains(name)) {
				return u"unknown variable '%1' at position %2"_q
					.arg(name)
					.arg(i);
			} else if (colon >= 0 && name != u"date"_q) {
				return u"variable '%1' takes no argument at position %2"_q
					.arg(name)
					.arg(i);
			}
			i = close + 1;
		} else if (ch == u'}') {
			if (i + 1 < templ.size() && templ[i + 1] == u'}') {
				i += 2;
				continue;
			}
			return u"unmatched '}' at position %1"_q.arg(i);
		} else {
			++i;
		}
	}
	return QString();
}

QString RenderNameTemplate(
		const QString &templ,
		const NameVars &vars) {
	auto result = QString();
	result.reserve(templ.size() + 64);
	auto i = int(0);
	while (i < templ.size()) {
		const auto ch = templ[i];
		if (ch == u'{') {
			if (i + 1 < templ.size() && templ[i + 1] == u'{') {
				result += u'{';
				i += 2;
				continue;
			}
			const auto close = templ.indexOf(u'}', i + 1);
			if (close < 0) {
				result += templ.mid(i);
				break;
			}
			const auto body = templ.mid(i + 1, close - i - 1);
			const auto colon = body.indexOf(u':');
			const auto name = (colon < 0) ? body : body.left(colon);
			const auto argument = (colon < 0)
				? QString()
				: body.mid(colon + 1);
			result += VariableValue(name, argument, vars);
			i = close + 1;
		} else if (ch == u'}'
			&& i + 1 < templ.size()
			&& templ[i + 1] == u'}') {
			result += u'}';
			i += 2;
		} else {
			result += ch;
			++i;
		}
	}
	return result;
}

QString SanitizePathSegment(const QString &name) {
	auto result = base::FileNameFromUserString(name).trimmed();
	return (result.isEmpty() || result == u"."_q || result == u".."_q)
		? u"_"_q
		: result;
}

QString BuildRelativePath(
		const QString &templ,
		const NameVars &vars) {
	const auto rendered = RenderNameTemplate(templ, vars);
	const auto segments = rendered.split(
		u'/',
		Qt::SkipEmptyParts);
	auto cleaned = QStringList();
	cleaned.reserve(segments.size());
	for (const auto &segment : segments) {
		cleaned.push_back(SanitizePathSegment(segment));
	}
	return cleaned.join(u'/');
}

QString NextAvailablePath(
		const QString &directory,
		const QString &relativePath,
		const Fn<bool(const QString &)> &exists) {
	const auto lastSlash = relativePath.lastIndexOf(u'/');
	const auto lastDot = relativePath.lastIndexOf(u'.');
	const auto hasExtension = lastDot > lastSlash;
	const auto base = hasExtension
		? relativePath.left(lastDot)
		: relativePath;
	const auto extension = hasExtension
		? relativePath.mid(lastDot)
		: QString();
	const auto prefix = directory
		+ (directory.endsWith(u'/') ? QString() : u"/"_q)
		+ base;
	auto result = prefix + extension;
	for (auto i = 2; exists(result) && i < kMaxDedupAttempts; ++i) {
		result = prefix + u" ("_q + QString::number(i) + u')' + extension;
	}
	return result;
}

QString NextAvailablePath(
		const QString &directory,
		const QString &relativePath) {
	return NextAvailablePath(directory, relativePath, [](const QString &p) {
		return QFileInfo::exists(p);
	});
}

} // namespace Cli
