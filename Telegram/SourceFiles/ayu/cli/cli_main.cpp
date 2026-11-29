// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_main.h"

#include "ayu/cli/cli_console.h"
#include "ayu/cli/cli_downloader.h"
#include "ayu/cli/cli_events.h"
#include "ayu/cli/cli_job_store.h"
#include "ayu/cli/cli_qr_login.h"
#include "ayu/cli/cli_sync.h"
#include "ayu/cli/cli_terminal_qr.h"
#include "boxes/connection_box.h"
#include "core/application.h"
#include "core/version.h"
#include "data/data_user.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_dc_options.h"
#include "settings.h"
#include "window/window_lock_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTextStream>

#include <crl/crl_async.h>

#include <atomic>
#include <cstdlib>
#include <memory>
#include <set>

namespace Cli {
namespace {

int gExitCode = Exit::kOk;
std::unique_ptr<Controller> gController;

[[nodiscard]] QString Version() {
	return QString::fromLatin1(AppVersionStr);
}

[[nodiscard]] QString FormatSize(int64 bytes) {
	const auto mb = double(bytes) / (1024.0 * 1024.0);
	if (mb < 1.0) {
		return QString::number(bytes) + u" B"_q;
	} else if (mb < 1024.0) {
		return QString::number(mb, 'f', 1) + u" MB"_q;
	}
	return QString::number(mb / 1024.0, 'f', 2) + u" GB"_q;
}

} // namespace

bool Enabled() {
	return cCliMode();
}

int ExitCode() {
	return gExitCode;
}

void SetExitCode(int code) {
	gExitCode = code;
}

const QString &Usage() {
	static const auto result = uR"(AyuGramCli [launcher options] <command> [options]

Launcher options (before the command, passed to AyuGram)
  -workdir <dir>          CLI data directory
  -debug                  write debug logs

Global options
  --profile safe|normal|fast
  --json                  NDJSON events on stdout, human logs on stderr
  --proxy <tg://socks?...|tg://proxy?...>
  --passcode-stdin        read the local passcode from stdin
  --dry-run               resolve and enumerate only, do not download

Commands
  help
  status
  login | logout
  download link <url>...
  download channel <peer target>
  download range <first post link> <last post link>
  jobs list | jobs resume <id> | jobs forget <id>
)"_q;
	return result;
}

Controller::Controller() = default;
Controller::~Controller() = default;

void Controller::start() {
	const auto parsed = ParseOptions(cRefCliArguments());
	if (!parsed.ok()) {
		PrintErrorLine(u"error: %1"_q.arg(parsed.error));
		PrintErrorLine(u"run 'AyuGramCli help' for usage."_q);
		return finish(Exit::kArgumentError);
	}
	_options = parsed.options;
	SetJsonEventsEnabled(_options.json);
	if (!applyGlobalOptions()) {
		return;
	}
	switch (_options.command) {
	case Command::Help:
		return showHelp();
	case Command::Status:
		return showStatus();
	case Command::Login:
		return startLogin();
	case Command::Logout:
		return startLogout();
	case Command::DownloadLink:
		return startDownloadLink();
	case Command::DownloadChannel:
		return startDownloadChannel();
	case Command::DownloadRange:
		return startDownloadRange();
	case Command::JobsList:
		return startJobsList();
	case Command::JobsResume:
		return startJobsResume();
	case Command::JobsForget:
		return startJobsForget();
	case Command::None:
		break;
	}
	showHelp();
}

void Controller::requestStop() {
	if (_finished) {
		return;
	}
	++_stopRequests;
	if (_jobRunning) {
		if (_stopRequests == 1) {
			PrintErrorLine(
				u"interrupting, waiting for the current file..."_q);
			return;
		}
		PrintErrorLine(u"forcing immediate exit"_q);
		FlushConsole();
		std::_Exit(Exit::kInterrupted);
	}
	PrintErrorLine(u"interrupted"_q);
	finish(Exit::kInterrupted);
}

void Controller::finish(int code) {
	if (_finished) {
		return;
	}
	_finished = true;
	SetExitCode(code);
	FlushConsole();
	Core::Quit();
}

void Controller::showHelp() {
	Print(Usage());
	finish(Exit::kOk);
}

bool Controller::applyGlobalOptions() {
	const auto unsupported = [&](const QString &name) {
		PrintErrorLine(
			u"error: '%1' is not implemented yet in this build"_q.arg(name));
		finish(Exit::kArgumentError);
		return false;
	};
	if (_options.attach) {
		return unsupported(u"--attach"_q);
	} else if (_options.testDc) {
		return unsupported(u"--test-dc"_q);
	} else if (_options.download.engine == Engine::Takeout) {
		return unsupported(u"--engine takeout"_q);
	}
	if (_options.proxy.isEmpty()) {
		return true;
	}
	const auto proxy = ProxiesBoxController::ProxyFromLink(_options.proxy);
	if (!proxy.valid()) {
		PrintErrorLine(u"error: could not parse --proxy link"_q);
		finish(Exit::kArgumentError);
		return false;
	}
	Core::App().setCurrentProxy(
		proxy,
		MTP::ProxyData::Settings::Enabled);
	return true;
}

bool Controller::ensureUnlocked() {
	if (!Core::App().passcodeLocked()) {
		return true;
	}
	PrintLine(u"this data directory is protected by a local passcode"_q);
	for (auto tries = 0; tries != 3; ++tries) {
		const auto passcode = _options.passcodeStdin
			? ReadStdinLine()
			: ReadHiddenLine(u"Passcode: "_q);
		if (passcode.isEmpty()) {
			continue;
		}
		const auto attempt = Window::TryPasscode(passcode);
		if (attempt == Window::PasscodeAttempt::Correct) {
			Core::App().unlockPasscode();
			return true;
		} else if (attempt == Window::PasscodeAttempt::Flood) {
			PrintErrorLine(u"error: too many wrong passcodes, wait a bit"_q);
			finish(Exit::kAuthError);
			return false;
		}
		PrintErrorLine(u"wrong passcode"_q);
	}
	PrintErrorLine(u"error: too many wrong passcodes"_q);
	finish(Exit::kAuthError);
	return false;
}

void Controller::startLogin() {
	auto &domain = Core::App().domain();
	if (!domain.started()) {
		PrintErrorLine(u"error: local storage is not started"_q);
		return finish(Exit::kInternalError);
	}
	if (!ensureUnlocked()) {
		return;
	}
	if (!_options.login.addAccount) {
		const auto &account = domain.active();
		if (account.sessionExists()) {
			PrintLine(u"already logged in as %1; use --add-account to link "
				"another account"_q.arg(account.session().user()->name()));
			return finish(Exit::kOk);
		}
	} else {
		domain.addActivated(MTP::Environment::Production);
	}
	_login = std::make_unique<QrLogin>(&domain.active(), _options.login);
	_login->start([=](LoginOutcome outcome) {
		if (!outcome.ok) {
			PrintErrorLine(u"error: %1"_q.arg(outcome.error));
			return finish(outcome.exitCode);
		}
		const auto &session = Core::App().domain().active().session();
		const auto user = session.user();
		PrintLine(u"logged in as %1, id %2, dc %3"_q
			.arg(user->name())
			.arg(user->id.value)
			.arg(session.mtp().mainDcId()));
		finish(Exit::kOk);
	});
}

void Controller::startLogout() {
	auto &domain = Core::App().domain();
	if (!domain.started()) {
		PrintErrorLine(u"error: local storage is not started"_q);
		return finish(Exit::kInternalError);
	}
	if (!ensureUnlocked()) {
		return;
	}
	auto &account = domain.active();
	if (!account.sessionExists()) {
		PrintErrorLine(u"error: not logged in"_q);
		return finish(Exit::kAuthError);
	}
	PrintLine(u"logging out..."_q);
	account.logOut();
	account.sessionChanges(
	) | rpl::on_next([=](Main::Session *session) {
		if (!session) {
			PrintLine(u"logged out"_q);
			finish(Exit::kOk);
		}
	}, _lifetime);
}

QString Controller::renderAccount(
		int index,
		Main::Account *account,
		bool active) const {
	auto header = u"account %1"_q.arg(index);
	if (active) {
		header += u" (active)"_q;
	}
	if (!account->sessionExists()) {
		return header + u": not logged in"_q;
	}
	const auto &session = account->session();
	const auto user = session.user();
	auto details = user->name();
	const auto username = user->username();
	if (!username.isEmpty()) {
		details += u" (@"_q + username + u')';
	}
	if (details.isEmpty()) {
		details = u"(unnamed)"_q;
	}
	return header + u": %1, id %2, dc %3, %4"_q
		.arg(details)
		.arg(user->id.value)
		.arg(session.mtp().mainDcId())
		.arg(session.mtp().isTestMode() ? u"test"_q : u"production"_q);
}

void Controller::showStatus() {
	const auto &domain = Core::App().domain();
	if (!domain.started()) {
		PrintErrorLine(u"error: local storage is not started"_q);
		return finish(Exit::kInternalError);
	}
	if (!ensureUnlocked()) {
		return;
	}
	const auto &accounts = domain.accounts();
	const auto active = &domain.active();
	auto loggedIn = 0;
	auto jsonAccounts = QJsonArray();
	if (!_options.json) {
		PrintLine(u"AyuGram Desktop CLI %1"_q.arg(Version()));
		PrintLine(u"work dir: %1"_q.arg(QDir::toNativeSeparators(
			cWorkingDir())));
		PrintLine(u"accounts: %1"_q.arg(accounts.size()));
	}
	for (const auto &entry : accounts) {
		const auto account = entry.account.get();
		const auto isActive = (account == active);
		const auto sessionExists = account->sessionExists();
		if (sessionExists) {
			++loggedIn;
		}
		if (!_options.json) {
			PrintLine(renderAccount(entry.index, account, isActive));
			continue;
		}
		auto object = QJsonObject();
		object.insert(u"index"_q, entry.index);
		object.insert(u"active"_q, isActive);
		object.insert(u"logged_in"_q, sessionExists);
		if (sessionExists) {
			const auto &session = account->session();
			const auto user = session.user();
			object.insert(u"user_id"_q, QString::number(user->id.value));
			object.insert(u"name"_q, user->name());
			object.insert(u"username"_q, user->username());
			object.insert(
				u"dc"_q,
				QString::number(session.mtp().mainDcId()));
			object.insert(u"test_dc"_q, session.mtp().isTestMode());
		}
		jsonAccounts.append(object);
	}
	auto budgetFiles = 0;
	auto budgetBytes = int64(0);
	if (active->sessionExists()) {
		const auto store = JobStore();
		if (store.ok()) {
			const auto budget = store.budgetWithin24h(
				active->session().userId().bare);
			budgetFiles = budget.first;
			budgetBytes = budget.second;
		}
	}
	if (_options.json) {
		auto root = QJsonObject();
		root.insert(u"event"_q, u"status"_q);
		root.insert(u"version"_q, Version());
		root.insert(u"work_dir"_q, QDir::toNativeSeparators(cWorkingDir()));
		root.insert(u"accounts"_q, jsonAccounts);
		root.insert(u"budget_files_24h"_q, budgetFiles);
		root.insert(u"budget_bytes_24h"_q, QString::number(budgetBytes));
		PrintLine(QString::fromUtf8(
			QJsonDocument(root).toJson(QJsonDocument::Compact)));
	} else {
		PrintLine(u"budget (24h): %1 files, %2"_q
			.arg(budgetFiles)
			.arg(FormatSize(budgetBytes)));
	}
	finish(loggedIn ? Exit::kOk : Exit::kAuthError);
}

void ApplyEarlyOptions() {
	const auto parsed = ParseOptions(cRefCliArguments());
	if (!parsed.ok() || parsed.options.proxy.isEmpty()) {
		return;
	}
	const auto proxy = ProxiesBoxController::ProxyFromLink(
		parsed.options.proxy);
	if (proxy.valid()) {
		Core::App().setCurrentProxy(
			proxy,
			MTP::ProxyData::Settings::Enabled);
	}
}

void Start() {
	WatchConsoleSignals();
	SetStopCallback([] { RequestStop(); });
	// WHY: the controller outlives start() for commands that finish
	// asynchronously; the process ends right after the event loop returns,
	// so the instance is deliberately never destroyed.
	gController = std::make_unique<Controller>();
	gController->start();
}

void RequestStop() {
	if (!gController) {
		SetExitCode(Exit::kInterrupted);
		return Core::Quit();
	}
	gController->requestStop();
}

} // namespace Cli
