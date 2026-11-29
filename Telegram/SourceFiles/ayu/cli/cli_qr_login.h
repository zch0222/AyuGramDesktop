// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/cli/cli_main.h"
#include "ayu/cli/cli_options.h"
#include "base/bytes.h"
#include "base/timer.h"
#include "core/core_cloud_password.h"
#include "mtproto/sender.h"
#include "rpl/lifetime.h"

namespace Main {
class Account;
} // namespace Main

namespace Cli {

struct LoginOutcome {
	bool ok = false;
	int exitCode = Exit::kAuthError;
	QString error;
};

// The windowless port of intro_qr.cpp: exports a login token, renders it in
// the terminal, follows the login-token updates, migrates to the target DC,
// and finishes the SRP two-step verification before creating the session.
class QrLogin final {
public:
	QrLogin(not_null<Main::Account*> account, const LoginOptions &options);
	~QrLogin();

	void start(Fn<void(LoginOutcome)> done);

private:
	void requestToken();
	void handleToken(const MTPauth_LoginToken &result);
	void handleTokenError(const MTP::Error &error);
	void showToken(const QByteArray &token);
	void importTo(int32 dcId, const QByteArray &token);
	void checkForTokenUpdate(const MTPUpdates &updates);
	void checkForTokenUpdate(const MTPUpdate &update);
	void scheduleRefresh(crl::time delay);
	void startPasswordCheck();
	void requestPasswordData();
	void passwordChecked();
	void passwordFailed(const MTP::Error &error);
	void handleSrpIdInvalid();
	void accepted(const MTPauth_Authorization &authorization);
	void checkDuplicate(const MTPUser &user);
	void createSession(const MTPUser &user);
	void finish(LoginOutcome outcome);
	void fail(int exitCode, const QString &error);

	not_null<Main::Account*> _account;
	LoginOptions _options;
	MTP::Sender _api;
	base::Timer _refreshTimer;
	base::Timer _timeoutTimer;
	Fn<void(LoginOutcome)> _done;
	Core::CloudPasswordState _passwordState;
	bytes::vector _passwordHash;
	crl::time _lastSrpIdInvalidTime = 0;
	int _passwordTries = 0;
	mtpRequestId _requestId = 0;
	bool _forceRefresh = false;
	bool _finished = false;
	rpl::lifetime _lifetime;

};

} // namespace Cli
