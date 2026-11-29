// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "base/basic_types.h"

namespace Cli {

void InitConsole();
void WatchConsoleSignals();

void SetStopCallback(Fn<void()> callback);
void RequestStop();
[[nodiscard]] bool StopRequested();

void Print(const QString &text);
void PrintLine(const QString &text = QString());
void PrintError(const QString &text);
void PrintErrorLine(const QString &text);
void FlushConsole();

[[nodiscard]] QString ReadStdinLine();
[[nodiscard]] QString ReadHiddenLine(const QString &prompt);
[[nodiscard]] bool StdoutIsTerminal();

} // namespace Cli
