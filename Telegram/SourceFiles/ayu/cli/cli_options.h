// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_rate_governor.h"

#include <QtCore/QDate>
#include <QtCore/QStringList>

#include <optional>

namespace Cli {

enum class Command {
	None,
	Help,
	Login,
	Logout,
	Status,
	DownloadLink,
	DownloadChannel,
	DownloadRange,
	JobsList,
	JobsResume,
	JobsForget,
};

enum class MediaKind {
	Video,
	Photo,
	PhotoVideo,
	Document,
	Audio,
	Voice,
	Round,
	Gif,
	All,
};

enum class QrMode {
	Ansi,
	Utf8,
	Ascii,
	PngFile,
};

enum class Engine {
	Direct,
	Takeout,
};

struct LoginOptions {
	bool addAccount = false;
	int timeoutSeconds = 300;
	QrMode qrMode = QrMode::Ansi;
	QString qrFile;
	bool passwordStdin = false;
	bool printQrLink = false;
};

struct DownloadOptions {
	QStringList links;
	QString peer;
	QString fromFile;
	QString outDir;
	QString nameTemplate;
	MediaKind mediaKind = MediaKind::Video;
	Engine engine = Engine::Direct;
	int64 fromId = 0;
	int64 toId = 0;
	QDate since;
	QDate until;
	int limit = 0;
	int64 minSize = 0;
	int64 maxSize = 0;
	int parallel = 1;
	bool single = false;
	bool writeMeta = false;
	bool resume = false;
};

struct Options {
	Command command = Command::None;
	RiskProfile profile = RiskProfile::Safe;
	bool json = false;
	QString proxy;
	bool passcodeStdin = false;
	bool dryRun = false;
	bool ignoreCooldown = false;
	bool iKnow = false;
	bool attach = false;
	bool testDc = false;
	LoginOptions login;
	DownloadOptions download;
	int64 jobId = 0;
};

struct ParsedOptions {
	Options options;
	QString error;

	[[nodiscard]] bool ok() const {
		return error.isEmpty();
	}
};

[[nodiscard]] ParsedOptions ParseOptions(const QStringList &args);
[[nodiscard]] std::optional<MediaKind> MediaKindForName(
	const QString &name);
[[nodiscard]] std::optional<int64> ParseSizeLimit(const QString &text);

} // namespace Cli
