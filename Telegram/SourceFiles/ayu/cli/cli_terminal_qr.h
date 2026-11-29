// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_options.h"

namespace Cli {

// Renders the login link as a scannable code on stdout, or saves it to
// |pngPath| for the PngFile mode. Returns false when the payload is empty
// or the PNG file could not be written.
[[nodiscard]] bool RenderTerminalQr(
	const QString &link,
	QrMode mode,
	const QString &pngPath);

void PrintQrInstructions();

} // namespace Cli
