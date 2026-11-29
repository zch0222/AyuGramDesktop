// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/cli/cli_downloader.h"

#include "ayu/cli/cli_naming.h"
#include "ayu/features/forward/ayu_sync.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_photo.h"
#include "main/main_session.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QStorageInfo>

namespace Cli {
namespace {

constexpr auto kSpaceMargin = int64(64) * 1024 * 1024;

[[nodiscard]] QString ExtensionOf(const QString &filename) {
	const auto dot = filename.lastIndexOf(u'.');
	return (dot >= 0 && dot + 1 < filename.size())
		? filename.mid(dot + 1)
		: QString();
}

} // namespace

DownloadInfo DownloadMedia(const DownloadRequest &request) {
	auto info = DownloadInfo();
	const auto data = request.media.document;
	const auto photo = request.media.photo;
	if (!data && !photo) {
		info.error = u"the message has no downloadable media"_q;
		return info;
	}
	auto directory = request.outDir;
	if (directory.isEmpty()) {
		directory = AyuSync::pathForSave(request.session);
	}
	if (directory.isEmpty() || !QDir().mkpath(directory)) {
		info.error = u"could not create the output directory"_q;
		return info;
	}

	auto filename = data
		? AyuSync::documentFileName(data)
		: (u"photo_"_q + QString::number(photo->getDC()) + u"_"_q
			+ QString::number(photo->id) + u".jpg"_q);
	if (data && filename.isEmpty()) {
		filename = u"file_"_q
			+ QString::number(data->getDC())
			+ u"_"_q
			+ QString::number(data->id);
	}
	auto vars = NameVars();
	vars.peer = request.media.peerLabel;
	vars.peerId = peerIsChannel(request.media.peerId)
		? peerToChannel(request.media.peerId).bare
		: peerIsChat(request.media.peerId)
		? peerToChat(request.media.peerId).bare
		: peerToUser(request.media.peerId).bare;
	vars.msgId = request.media.msgId.bare;
	vars.groupId = request.media.groupId;
	vars.filename = filename;
	vars.extension = ExtensionOf(filename);
	vars.docId = data ? int64(data->id) : 0;
	vars.dc = data ? data->getDC() : photo->getDC();
	vars.date = request.media.date;
	const auto templ = request.nameTemplate.isEmpty()
		? kDefaultNameTemplate
		: request.nameTemplate;
	auto relative = BuildRelativePath(templ, vars);
	if (relative.isEmpty()) {
		relative = filename;
	}
	auto target = QDir(directory).filePath(relative);
	if (target.isEmpty()) {
		info.error = u"could not build the target file name"_q;
		return info;
	}
	const auto expectedSize = data
		? data->size
		: photo->imageByteSize(Data::PhotoSize::Large);
	const auto complete = [&](const QFileInfo &existing) {
		return existing.isFile()
			&& (expectedSize <= 0
				? existing.size() > 0
				: existing.size() == expectedSize);
	};
	if (complete(QFileInfo(target))) {
		info.ok = true;
		info.skipped = true;
		info.path = target;
		return info;
	}
	const auto reuseExisting = !request.reusePath.isEmpty()
		&& QFileInfo(request.reusePath).absoluteFilePath()
			== QFileInfo(target).absoluteFilePath();
	if (QFileInfo(target).isFile() && !reuseExisting) {
		target = NextAvailablePath(directory, relative);
	}
	if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
		info.error = u"could not create the output directory"_q;
		return info;
	}

	info.path = target;
	const auto storage = QStorageInfo(QFileInfo(target).absolutePath());
	if (expectedSize > 0
		&& storage.isValid()
		&& storage.bytesAvailable() < expectedSize + kSpaceMargin) {
		info.error = u"not enough free disk space for this file"_q;
		return info;
	}

	if (request.governor) {
		const auto plan = request.governor->acquire(
			RequestClass::File,
			request.cancelled);
		if (plan.suspended) {
			info.suspended = true;
			info.resumeNotBefore = plan.resumeNotBefore;
			info.error = u"rate governor paused file downloads"_q;
			return info;
		}
	}

	auto options = AyuSync::DownloadOptions{
		.targetPath = target,
		.progress = request.progress,
		.cancelled = request.cancelled,
	};
	const auto result = data
		? AyuSync::loadDocument(
			request.session,
			data,
			request.media.fullId,
			options)
		: AyuSync::loadPhoto(
			request.session,
			photo,
			request.media.fullId,
			options);
	switch (result.outcome) {
	case AyuSync::DownloadOutcome::Completed:
		info.ok = true;
		info.path = result.path;
		if (request.governor) {
			request.governor->recordFileDone(expectedSize, crl::now());
			request.governor->onSuccess(RequestClass::File);
		}
		break;
	case AyuSync::DownloadOutcome::Cancelled:
		info.cancelled = true;
		info.error = u"cancelled"_q;
		break;
	case AyuSync::DownloadOutcome::TimedOut:
		info.stalled = true;
		info.error = u"download stalled"_q;
		break;
	case AyuSync::DownloadOutcome::Failed:
		info.error = u"download failed"_q;
		break;
	}
	return info;
}

} // namespace Cli
