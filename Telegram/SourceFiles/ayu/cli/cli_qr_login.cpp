// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_qr_login.h"

#include "ayu/cli/cli_console.h"
#include "ayu/cli/cli_terminal_qr.h"
#include "base/algorithm.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "config.h"
#include "core/application.h"
#include "main/main_account.h"
#include "main/main_app_config.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "mtproto/mtp_instance.h"
#include "storage/localstorage.h"
#include "storage/storage_account.h"

namespace Cli {
namespace {

constexpr auto kMaxPasswordTries = 3;

} // namespace

QrLogin::QrLogin(
	not_null<Main::Account*> account,
	const LoginOptions &options)
: _account(account)
, _options(options)
, _api(&_account->mtp()) {
}

QrLogin::~QrLogin() = default;

void QrLogin::start(Fn<void(LoginOutcome)> done) {
	_done = std::move(done);
	PrintQrInstructions();
	_account->mtpUpdates(
	) | rpl::on_next([=](const MTPUpdates &updates) {
		checkForTokenUpdate(updates);
	}, _lifetime);
	_timeoutTimer.setCallback([=] {
		fail(Exit::kAuthError, u"login timed out after %1 seconds"_q.arg(
			_options.timeoutSeconds));
	});
	_timeoutTimer.callOnce(crl::time(_options.timeoutSeconds) * 1000);
	requestToken();
}

void QrLogin::requestToken() {
	if (_finished || _requestId) {
		return;
	}
	_requestId = _api.request(MTPauth_ExportLoginToken(
		MTP_int(ApiId),
		MTP_string(ApiHash),
		MTP_vector<MTPlong>(0)
	)).done([=](const MTPauth_LoginToken &result) {
		_requestId = 0;
		handleToken(result);
	}).fail([=](const MTP::Error &error) {
		_requestId = 0;
		handleTokenError(error);
	}).send();
}

void QrLogin::handleToken(const MTPauth_LoginToken &result) {
	if (_finished) {
		return;
	}
	result.match([&](const MTPDauth_loginToken &data) {
		showToken(data.vtoken().v);
		if (base::take(_forceRefresh)) {
			requestToken();
			return;
		}
		const auto left = data.vexpires().v - base::unixtime::now();
		scheduleRefresh(crl::time(std::max(left, 1)) * 1000);
	}, [&](const MTPDauth_loginTokenMigrateTo &data) {
		importTo(data.vdc_id().v, data.vtoken().v);
	}, [&](const MTPDauth_loginTokenSuccess &data) {
		accepted(data.vauthorization());
	});
}

void QrLogin::handleTokenError(const MTP::Error &error) {
	if (_finished) {
		return;
	}
	if (error.type() == u"SESSION_PASSWORD_NEEDED"_q) {
		return startPasswordCheck();
	} else if (base::take(_forceRefresh)) {
		return requestToken();
	} else if (MTP::IsFloodError(error)) {
		return fail(Exit::kRiskStop, u"rate limited by the server (%1); "
			"try again later"_q.arg(error.type()));
	}
	fail(Exit::kAuthError, error.type());
}

void QrLogin::showToken(const QByteArray &token) {
	const auto encoded = token.toBase64(QByteArray::Base64UrlEncoding);
	const auto link = u"tg://login?token="_q + QString::fromLatin1(encoded);
	if (_options.printQrLink || StdoutIsTerminal()) {
		PrintLine(u"login link: %1"_q.arg(link));
	}
	if (!RenderTerminalQr(link, _options.qrMode, _options.qrFile)) {
		PrintErrorLine(u"warning: could not render the login code"_q);
	}
}

void QrLogin::importTo(int32 dcId, const QByteArray &token) {
	if (_finished) {
		return;
	}
	_api.instance().setMainDcId(dcId);
	_requestId = _api.request(MTPauth_ImportLoginToken(
		MTP_bytes(token)
	)).done([=](const MTPauth_LoginToken &result) {
		_requestId = 0;
		handleToken(result);
	}).fail([=](const MTP::Error &error) {
		_requestId = 0;
		handleTokenError(error);
	}).toDC(dcId).send();
}

void QrLogin::checkForTokenUpdate(const MTPUpdates &updates) {
	updates.match([&](const MTPDupdateShort &data) {
		checkForTokenUpdate(data.vupdate());
	}, [&](const MTPDupdates &data) {
		for (const auto &update : data.vupdates().v) {
			checkForTokenUpdate(update);
		}
	}, [&](const MTPDupdatesCombined &data) {
		for (const auto &update : data.vupdates().v) {
			checkForTokenUpdate(update);
		}
	}, [](const auto &) {
	});
}

void QrLogin::checkForTokenUpdate(const MTPUpdate &update) {
	update.match([&](const MTPDupdateLoginToken &data) {
		if (_requestId) {
			_forceRefresh = true;
		} else {
			_refreshTimer.cancel();
			requestToken();
		}
	}, [](const auto &) {
	});
}

void QrLogin::scheduleRefresh(crl::time delay) {
	_refreshTimer.setCallback([=] { requestToken(); });
	_refreshTimer.callOnce(delay);
}

void QrLogin::startPasswordCheck() {
	if (_finished) {
		return;
	}
	PrintLine(u"two-step verification is enabled for this account"_q);
	requestPasswordData();
}

void QrLogin::requestPasswordData() {
	if (_finished) {
		return;
	}
	_requestId = _api.request(MTPaccount_GetPassword(
	)).done([=](const MTPaccount_Password &result) {
		_requestId = 0;
		result.match([&](const MTPDaccount_password &data) {
			base::RandomAddSeed(bytes::make_span(data.vsecure_random().v));
			_passwordState = Core::ParseCloudPasswordState(data);
			passwordChecked();
		});
	}).fail([=](const MTP::Error &error) {
		_requestId = 0;
		passwordFailed(error);
	}).send();
}

void QrLogin::passwordChecked() {
	if (_finished) {
		return;
	}
	if (!_passwordState.mtp.request) {
		if (_passwordState.mtp.unknownAlgorithm) {
			return fail(Exit::kAuthError, u"the password uses an algorithm "
				"this build cannot compute"_q);
		}
		return fail(Exit::kAuthError, u"the password was removed, restart "
			"the login"_q);
	}
	const auto password = _options.passwordStdin
		? ReadStdinLine()
		: ReadHiddenLine(u"Two-step verification password: "_q);
	if (password.isEmpty()) {
		return fail(Exit::kAuthError, u"empty password"_q);
	}
	const auto passwordUtf8 = password.toUtf8();
	_passwordHash = Core::ComputeCloudPasswordHash(
		_passwordState.mtp.request.algo,
		bytes::make_span(passwordUtf8));
	const auto check = Core::ComputeCloudPasswordCheck(
		_passwordState.mtp.request,
		_passwordHash);
	if (!check) {
		return fail(Exit::kAuthError, u"could not compute the password "
			"check"_q);
	}
	_passwordState.mtp.request.id = 0;
	_requestId = _api.request(MTPauth_CheckPassword(
		check.result
	)).done([=](const MTPauth_Authorization &result) {
		_requestId = 0;
		accepted(result);
	}).fail([=](const MTP::Error &error) {
		_requestId = 0;
		passwordFailed(error);
	}).send();
}

void QrLogin::passwordFailed(const MTP::Error &error) {
	if (_finished) {
		return;
	}
	if (MTP::IsFloodError(error)) {
		return fail(Exit::kRiskStop, u"rate limited while checking the "
			"password (%1); try again later"_q.arg(error.type()));
	}
	const auto &type = error.type();
	if (type == u"PASSWORD_HASH_INVALID"_q
		|| type == u"SRP_PASSWORD_CHANGED"_q) {
		if (++_passwordTries >= kMaxPasswordTries) {
			return fail(Exit::kAuthError, u"too many wrong passwords"_q);
		}
		PrintErrorLine(u"wrong password"_q);
		return requestPasswordData();
	} else if (type == u"SRP_ID_INVALID"_q) {
		return handleSrpIdInvalid();
	} else if (type == u"PASSWORD_EMPTY"_q
		|| type == u"AUTH_KEY_UNREGISTERED"_q) {
		_passwordTries = 0;
		return requestToken();
	}
	fail(Exit::kAuthError, type);
}

void QrLogin::handleSrpIdInvalid() {
	const auto now = crl::now();
	if (_lastSrpIdInvalidTime > 0
		&& now - _lastSrpIdInvalidTime < Core::kHandleSrpIdInvalidTimeout) {
		return fail(Exit::kAuthError, u"the server rejected the password "
			"request twice"_q);
	}
	_lastSrpIdInvalidTime = now;
	requestPasswordData();
}

void QrLogin::accepted(const MTPauth_Authorization &authorization) {
	if (_finished) {
		return;
	}
	authorization.match([&](const MTPDauth_authorization &data) {
		const auto &user = data.vuser();
		if (user.type() != mtpc_user || !user.c_user().is_self()) {
			return fail(Exit::kAuthError, u"the server returned an "
				"unexpected user"_q);
		}
		checkDuplicate(user);
	}, [&](const MTPDauth_authorizationSignUpRequired &data) {
		fail(Exit::kAuthError, u"this account is not registered and the CLI "
			"does not support sign up"_q);
	});
}

void QrLogin::checkDuplicate(const MTPUser &user) {
	for (const auto &entry : Core::App().domain().accounts()) {
		const auto other = entry.account.get();
		if (other == _account.get()) {
			continue;
		}
		const auto session = other->maybeSession();
		if (!session
			|| other->mtp().environment() != _account->mtp().environment()) {
			continue;
		}
		if (session->userId() != UserId(user.c_user().vid())) {
			continue;
		}
		PrintErrorLine(u"this account is already authorized in this data "
			"directory"_q);
		_account->logOut();
		Core::App().domain().activate(other);
		Local::sync();
		return finish({ .ok = true, .exitCode = Exit::kOk });
	}
	createSession(user);
}

void QrLogin::createSession(const MTPUser &user) {
	auto settings = std::make_unique<Main::SessionSettings>();
	_account->createSession(user, std::move(settings));
	_account->local().enforceModernStorageIdBots();
	_account->local().writeMtpData();
	_account->appConfig().refresh();
	Local::sync();
	finish({ .ok = true, .exitCode = Exit::kOk });
}

void QrLogin::finish(LoginOutcome outcome) {
	if (_finished) {
		return;
	}
	_finished = true;
	_refreshTimer.cancel();
	_timeoutTimer.cancel();
	if (_requestId) {
		_api.request(base::take(_requestId)).cancel();
	}
	const auto done = std::move(_done);
	if (done) {
		done(std::move(outcome));
	}
}

void QrLogin::fail(int exitCode, const QString &error) {
	finish({ .ok = false, .exitCode = exitCode, .error = error });
}

} // namespace Cli
