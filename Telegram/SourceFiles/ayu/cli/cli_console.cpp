// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_console.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <memory>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#else
#include <csignal>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <QtCore/QObject>
#include <QtCore/QSocketNotifier>
#endif

namespace Cli {
namespace {

std::atomic<bool> gStopRequested = false;
Fn<void()> gStopCallback;

void FireStop() {
	gStopRequested = true;
	if (gStopCallback) {
		gStopCallback();
	}
}

void WriteUtf8(std::FILE *file, const QString &text) {
	const auto utf8 = text.toUtf8();
	if (!utf8.isEmpty()) {
		std::fwrite(utf8.constData(), 1, size_t(utf8.size()), file);
	}
}

#ifdef Q_OS_WIN

void SetupWindowsConsole() {
	AttachConsole(ATTACH_PARENT_PROCESS);

	const auto usable = [](DWORD id) {
		const auto handle = GetStdHandle(id);
		return handle != nullptr
			&& handle != INVALID_HANDLE_VALUE
			&& GetFileType(handle) != FILE_TYPE_UNKNOWN;
	};
	if (!usable(STD_OUTPUT_HANDLE)) {
		FILE *reopened = nullptr;
		freopen_s(&reopened, "CONOUT$", "w", stdout);
	}
	if (!usable(STD_ERROR_HANDLE)) {
		FILE *reopened = nullptr;
		freopen_s(&reopened, "CONOUT$", "w", stderr);
	}
	_setmode(_fileno(stdout), _O_TEXT);
	_setmode(_fileno(stderr), _O_TEXT);
	SetConsoleOutputCP(CP_UTF8);

	const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
	auto mode = DWORD(0);
	if (GetConsoleMode(output, &mode)) {
		SetConsoleMode(
			output,
			mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
	}
}

BOOL WINAPI ConsoleCtrlHandler(DWORD type) {
	switch (type) {
	case CTRL_C_EVENT:
	case CTRL_BREAK_EVENT:
	case CTRL_CLOSE_EVENT:
		RequestStop();
		return TRUE;
	}
	return FALSE;
}

#else // Q_OS_WIN

int gSignalPipe[2] = { -1, -1 };

extern "C" void ConsoleSignalHandler(int) {
	if (gSignalPipe[1] >= 0) {
		const auto byte = char(1);
		write(gSignalPipe[1], &byte, 1);
	}
}

void SetupPosixSignals() {
	if (::pipe(gSignalPipe) != 0) {
		return;
	}
	for (auto i = 0; i != 2; ++i) {
		const auto flags = fcntl(gSignalPipe[i], F_GETFL);
		if (flags >= 0) {
			fcntl(gSignalPipe[i], F_SETFL, flags | O_NONBLOCK);
		}
	}
	struct sigaction action = {};
	action.sa_handler = &ConsoleSignalHandler;
	sigemptyset(&action.sa_mask);
	action.sa_flags = SA_RESTART;
	sigaction(SIGINT, &action, nullptr);
	sigaction(SIGTERM, &action, nullptr);
}

#endif // Q_OS_WIN

} // namespace

void InitConsole() {
	static auto inited = false;
	if (inited) {
		return;
	}
	inited = true;
#ifdef Q_OS_WIN
	SetupWindowsConsole();
	SetConsoleCtrlHandler(&ConsoleCtrlHandler, TRUE);
#else // Q_OS_WIN
	SetupPosixSignals();
#endif // Q_OS_WIN
}

void WatchConsoleSignals() {
#ifndef Q_OS_WIN
	if (gSignalPipe[0] < 0) {
		return;
	}
	static std::unique_ptr<QSocketNotifier> notifier;
	if (notifier) {
		return;
	}
	notifier = std::make_unique<QSocketNotifier>(
		gSignalPipe[0],
		QSocketNotifier::Read);
	QObject::connect(notifier.get(), &QSocketNotifier::activated, [=] {
		auto buffer = std::array<char, 64>();
		auto signals = 0;
		auto received = ssize_t();
		while ((received = ::read(
				gSignalPipe[0],
				buffer.data(),
				buffer.size())) > 0) {
			signals += int(received);
		}
		for (auto i = 0; i != signals; ++i) {
			FireStop();
		}
	});
#endif // Q_OS_WIN
}

void SetStopCallback(Fn<void()> callback) {
	gStopCallback = std::move(callback);
}

void RequestStop() {
	gStopRequested = true;
#ifdef Q_OS_WIN
	if (const auto app = QCoreApplication::instance()) {
		QMetaObject::invokeMethod(app, [] { FireStop(); }, Qt::QueuedConnection);
	}
#else // Q_OS_WIN
	if (gSignalPipe[1] >= 0) {
		const auto byte = char(1);
		write(gSignalPipe[1], &byte, 1);
	} else {
		FireStop();
	}
#endif // Q_OS_WIN
}

bool StopRequested() {
	return gStopRequested.load();
}

void Print(const QString &text) {
	WriteUtf8(stdout, text);
}

void PrintLine(const QString &text) {
	WriteUtf8(stdout, text + '\n');
	FlushConsole();
}

void PrintError(const QString &text) {
	WriteUtf8(stderr, text);
	FlushConsole();
}

void PrintErrorLine(const QString &text) {
	WriteUtf8(stderr, text + '\n');
	FlushConsole();
}

void FlushConsole() {
	std::fflush(stdout);
	std::fflush(stderr);
}

QString ReadStdinLine() {
	auto result = QByteArray();
	auto c = std::fgetc(stdin);
	while (c != EOF && c != '\n') {
		if (c != '\r') {
			result.append(char(c));
		}
		c = std::fgetc(stdin);
	}
	return QString::fromUtf8(result);
}

QString ReadHiddenLine(const QString &prompt) {
	Print(prompt);
	FlushConsole();
#ifdef Q_OS_WIN
	const auto input = GetStdHandle(STD_INPUT_HANDLE);
	auto mode = DWORD(0);
	const auto changed = (GetConsoleMode(input, &mode) != 0);
	if (changed) {
		SetConsoleMode(input, mode & ~ENABLE_ECHO_INPUT);
	}
	const auto result = ReadStdinLine();
	if (changed) {
		SetConsoleMode(input, mode);
	}
#else // Q_OS_WIN
	struct termios old = {};
	const auto changed = (tcgetattr(STDIN_FILENO, &old) == 0);
	if (changed) {
		auto updated = old;
		updated.c_lflag &= ~ECHO;
		tcsetattr(STDIN_FILENO, TCSANOW, &updated);
	}
	const auto result = ReadStdinLine();
	if (changed) {
		tcsetattr(STDIN_FILENO, TCSANOW, &old);
	}
#endif // Q_OS_WIN
	PrintLine();
	return result;
}

bool StdoutIsTerminal() {
#ifdef Q_OS_WIN
	return _isatty(_fileno(stdout)) != 0;
#else // Q_OS_WIN
	return isatty(STDOUT_FILENO) != 0;
#endif // Q_OS_WIN
}

} // namespace Cli
