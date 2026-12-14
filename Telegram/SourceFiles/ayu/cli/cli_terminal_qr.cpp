// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_terminal_qr.h"

#include "ayu/cli/cli_console.h"
#include "qr/qr_generate.h"

#include <QtGui/QPainter>

namespace Cli {
namespace {

constexpr auto kQuietZone = 4;
constexpr auto kPngPixel = 8;

[[nodiscard]] bool Dark(const Qr::Data &data, int x, int y) {
	const auto inner = (x >= 0)
		&& (y >= 0)
		&& (x < data.size)
		&& (y < data.size);
	return inner && data.values[y * data.size + x];
}

[[nodiscard]] QString BuildBlocks(
		const Qr::Data &data,
		bool colorized) {
	auto result = QString();
	const auto width = data.size + kQuietZone * 2;
	const auto height = data.size + kQuietZone * 2;
	result.reserve((width + 1) * ((height + 1) / 2));
	for (auto y = -kQuietZone; y < data.size + kQuietZone; y += 2) {
		if (colorized) {
			result += u"\x1b[30;47m"_q;
		}
		for (auto x = -kQuietZone; x < data.size + kQuietZone; ++x) {
			const auto top = Dark(data, x, y);
			const auto bottom = Dark(data, x, y + 1);
			result += top
				? (bottom ? u'\u2588' : u'\u2580')
				: (bottom ? u'\u2584' : u' ');
		}
		if (colorized) {
			result += u"\x1b[0m"_q;
		}
		result += u'\n';
	}
	return result;
}

[[nodiscard]] QString BuildAscii(const Qr::Data &data) {
	auto result = QString();
	const auto width = data.size + kQuietZone * 2;
	const auto height = data.size + kQuietZone * 2;
	result.reserve((width * 2 + 1) * height);
	for (auto y = -kQuietZone; y < data.size + kQuietZone; ++y) {
		for (auto x = -kQuietZone; x < data.size + kQuietZone; ++x) {
			result += Dark(data, x, y) ? u"##"_q : u"  "_q;
		}
		result += u'\n';
	}
	return result;
}

[[nodiscard]] QImage BuildPng(const Qr::Data &data, int pixel) {
	const auto side = (data.size + kQuietZone * 2) * pixel;
	auto result = QImage(side, side, QImage::Format_ARGB32_Premultiplied);
	result.fill(Qt::white);
	auto p = QPainter(&result);
	for (auto y = 0; y != data.size; ++y) {
		for (auto x = 0; x != data.size; ++x) {
			if (Dark(data, x, y)) {
				p.fillRect(
					(x + kQuietZone) * pixel,
					(y + kQuietZone) * pixel,
					pixel,
					pixel,
					Qt::black);
			}
		}
	}
	return result;
}

} // namespace

bool RenderTerminalQr(
		const QString &link,
		QrMode mode,
		const QString &pngPath) {
	if (link.isEmpty()) {
		return false;
	}
	const auto data = Qr::Encode(link, Qr::Redundancy::Default);
	if (data.size <= 0) {
		return false;
	}
	switch (mode) {
	case QrMode::Ansi:
		Print(BuildBlocks(data, true));
		return true;
	case QrMode::Utf8:
		Print(BuildBlocks(data, false));
		return true;
	case QrMode::Ascii:
		Print(BuildAscii(data));
		return true;
	case QrMode::PngFile: {
		if (pngPath.isEmpty()) {
			return false;
		}
		const auto image = BuildPng(data, kPngPixel);
		return image.save(pngPath);
	} break;
	}
	return false;
}

void PrintQrInstructions() {
	PrintLine(u"Scan this code with your phone:"_q);
	PrintLine(u"  Telegram -> Settings -> Devices -> Link Desktop Device"_q);
	PrintLine(u"Keep this window open until the login finishes."_q);
}

} // namespace Cli
