// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

#include <QtCore/QDateTime>

namespace Cli {

struct NameVars {
	QString peer;
	int64 peerId = 0;
	int64 msgId = 0;
	int64 groupId = 0;
	QString filename;
	QString extension;
	int64 docId = 0;
	int dc = 0;
	QDateTime date;
};

inline const QString kDefaultNameTemplate
	= u"{peer}/{msg_id}_{filename}"_q;

[[nodiscard]] QString ValidateNameTemplate(const QString &templ);
[[nodiscard]] QString RenderNameTemplate(
	const QString &templ,
	const NameVars &vars);

[[nodiscard]] QString SanitizePathSegment(const QString &name);
[[nodiscard]] QString BuildRelativePath(
	const QString &templ,
	const NameVars &vars);

[[nodiscard]] QString NextAvailablePath(
	const QString &directory,
	const QString &relativePath,
	const Fn<bool(const QString &)> &exists);
[[nodiscard]] QString NextAvailablePath(
	const QString &directory,
	const QString &relativePath);

} // namespace Cli
