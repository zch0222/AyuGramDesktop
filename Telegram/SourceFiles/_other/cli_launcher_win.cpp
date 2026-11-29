// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
//
// AyuGramCli.exe: console-subsystem launcher for "AyuGram.exe -cli ...".
// It inherits the console handles, forwards the exit code and stays
// transparent to Ctrl+C so the child can finish its graceful stop.

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

[[nodiscard]] std::wstring QuoteArg(const std::wstring &arg) {
	if (!arg.empty()
		&& arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
		return arg;
	}
	auto result = std::wstring(L"\"");
	auto backslashes = 0;
	for (const auto c : arg) {
		if (c == L'\\') {
			++backslashes;
			continue;
		}
		if (c == L'"') {
			result.append(backslashes * 2 + 1, L'\\');
			result.push_back(L'"');
		} else {
			result.append(backslashes, L'\\');
			result.push_back(c);
		}
		backslashes = 0;
	}
	result.append(backslashes * 2, L'\\');
	result.push_back(L'"');
	return result;
}

[[nodiscard]] std::wstring OwnDirectory() {
	auto buffer = std::wstring(MAX_PATH, L'\0');
	const auto length = GetModuleFileNameW(
		nullptr,
		buffer.data(),
		DWORD(buffer.size()));
	if (!length) {
		return std::wstring();
	}
	buffer.resize(length);
	const auto slash = buffer.find_last_of(L"\\/");
	return (slash == std::wstring::npos)
		? std::wstring()
		: buffer.substr(0, slash + 1);
}

[[nodiscard]] bool FileExists(const std::wstring &path) {
	const auto attributes = GetFileAttributesW(path.c_str());
	return attributes != INVALID_FILE_ATTRIBUTES
		&& !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

void PrintError(const wchar_t *message) {
	std::fwprintf(stderr, L"AyuGramCli: %ls\n", message);
}

} // namespace

int wmain(int argc, wchar_t *argv[]) {
	const auto directory = OwnDirectory();
	const auto exe = directory + L"AyuGram.exe";
	if (directory.empty() || !FileExists(exe)) {
		PrintError(L"AyuGram.exe not found next to this launcher.");
		return 1;
	}
	auto before = std::vector<std::wstring>();
	auto cli = std::vector<std::wstring>();
	for (auto i = 1; i < argc; ++i) {
		const auto argument = std::wstring(argv[i]);
		if (argument == L"-workdir" && i + 1 < argc) {
			before.push_back(argument);
			before.push_back(argv[++i]);
		} else if (argument == L"-debug") {
			before.push_back(argument);
		} else {
			cli.push_back(argument);
		}
	}
	auto commandLine = QuoteArg(exe);
	for (const auto &argument : before) {
		commandLine += L' ' + QuoteArg(argument);
	}
	commandLine += L" -cli";
	for (const auto &argument : cli) {
		commandLine += L' ' + QuoteArg(argument);
	}

	auto startup = STARTUPINFOW();
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
	startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	auto process = PROCESS_INFORMATION();
	const auto created = CreateProcessW(
		nullptr,
		commandLine.data(),
		nullptr,
		nullptr,
		TRUE,
		0,
		nullptr,
		nullptr,
		&startup,
		&process);
	if (!created) {
		PrintError(L"could not start AyuGram.exe.");
		return 1;
	}
	CloseHandle(process.hThread);
	// The child attached to this console receives the Ctrl+C instead;
	// the launcher just waits so the shell stays blocked until it exits.
	SetConsoleCtrlHandler(nullptr, TRUE);
	WaitForSingleObject(process.hProcess, INFINITE);
	auto code = DWORD(1);
	GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hProcess);
	return int(code);
}
