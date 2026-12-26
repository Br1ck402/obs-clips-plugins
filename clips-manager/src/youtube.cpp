#include "youtube.hpp"
#include "common.hpp"

#include <util/bmem.h>

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QVBoxLayout>

static const char *kTokenUrl = "https://oauth2.googleapis.com/token";

static QString ConfigPath()
{
	char *p = obs_module_config_path("youtube.json");
	const QString s = p ? QString::fromUtf8(p) : QString();
	bfree(p);
	return s;
}

static QString RandomToken(int bytes)
{
	QByteArray rnd;
	for (int i = 0; i < bytes; ++i)
		rnd.append(char(QRandomGenerator::system()->bounded(256)));
	return QString::fromLatin1(
		rnd.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

static QString ErrorText(QNetworkReply *r, const QByteArray &data)
{
	const QJsonObject e = QJsonDocument::fromJson(data).object().value("error").toObject();
	const QString msg = e.value("message").toString();
	if (!msg.isEmpty())
		return msg;
	return r->errorString();
}

/* ====================== YouTubeClient ====================== */

YouTubeClient::YouTubeClient(QObject *parent) : QObject(parent)
{
	load();
}

void YouTubeClient::load()
{
	QFile f(ConfigPath());
	if (!f.open(QIODevice::ReadOnly))
		return;
	const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
	clientId_ = o.value("client_id").toString();
	clientSecret_ = o.value("client_secret").toString();
	refreshToken_ = o.value("refresh_token").toString();
	autoUpload_ = o.value("auto_upload").toBool(false);
	autoPrivacy_ = o.value("auto_privacy").toString("private");
	autoDescription_ = o.value("auto_description").toString();
}

void YouTubeClient::save() const
{
	const QString path = ConfigPath();
	if (path.isEmpty())
		return;
	QDir().mkpath(QFileInfo(path).absolutePath());

	QJsonObject o;
	o["client_id"] = clientId_;
	o["client_secret"] = clientSecret_;
	o["refresh_token"] = refreshToken_;
	o["auto_upload"] = autoUpload_;
	o["auto_privacy"] = autoPrivacy_;
	o["auto_description"] = autoDescription_;

	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return;
	f.write(QJsonDocument(o).toJson());
	f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
}

void YouTubeClient::setCredentials(const QString &id, const QString &secret)
{
	clientId_ = id;
	clientSecret_ = secret;
	save();
}

void YouTubeClient::setAutoOptions(bool enabled, const QString &privacy,
				   const QString &description)
{
	autoUpload_ = enabled;
	autoPrivacy_ = privacy.isEmpty() ? QStringLiteral("private") : privacy;
	autoDescription_ = description;
	save();
}

void YouTubeClient::signIn()
{
	if (clientId_.isEmpty() || clientSecret_.isEmpty()) {
		emit authFailed(T("YouTube.NoCredentials"));
		return;
	}

	if (server_) {
		server_->close();
		server_->deleteLater();
	}
	server_ = new QTcpServer(this);
	if (!server_->listen(QHostAddress::LocalHost, 0)) {
		emit authFailed(server_->errorString());
		return;
	}
	redirectUri_ = QString("http://127.0.0.1:%1").arg(server_->serverPort());

	verifier_ = RandomToken(48);
	state_ = RandomToken(16);
	const QString challenge = QString::fromLatin1(
		QCryptographicHash::hash(verifier_.toLatin1(), QCryptographicHash::Sha256)
			.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));

	connect(server_, &QTcpServer::newConnection, this, &YouTubeClient::onAuthConnection);

	QUrlQuery q;
	q.addQueryItem("client_id", clientId_);
	q.addQueryItem("redirect_uri", redirectUri_);
	q.addQueryItem("response_type", "code");
	q.addQueryItem("scope", "https://www.googleapis.com/auth/youtube.upload");
	q.addQueryItem("code_challenge", challenge);
	q.addQueryItem("code_challenge_method", "S256");
	q.addQueryItem("state", state_);
	q.addQueryItem("access_type", "offline");
	q.addQueryItem("prompt", "consent");

	QUrl url("https://accounts.google.com/o/oauth2/v2/auth");
	url.setQuery(q);
	QDesktopServices::openUrl(url); // Google запрещает вход во встроенных окнах — только системный браузер
}

void YouTubeClient::onAuthConnection()
{
	QTcpSocket *sock = server_->nextPendingConnection();
	if (!sock)
		return;
	connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);

	connect(sock, &QTcpSocket::readyRead, this, [this, sock] {
		const QByteArray req = sock->readAll();
		const QList<QByteArray> line = req.left(req.indexOf("\r\n")).split(' ');
		const QUrlQuery q(QUrl(QStringLiteral("http://127.0.0.1") + QString::fromLatin1(line.value(1))));
		const QString code = q.queryItemValue("code");
		const QString err = q.queryItemValue("error");

		auto respond = [sock](const QByteArray &statusLine, const QString &text) {
			const QByteArray body =
				("<html><head><meta charset=\"utf-8\"></head><body style=\"font-family:sans-serif;"
				 "text-align:center;margin-top:20vh\"><h2>" +
				 text + "</h2></body></html>")
					.toUtf8();
			sock->write("HTTP/1.1 " + statusLine +
				    "\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n"
				    "Content-Length: " +
				    QByteArray::number(body.size()) + "\r\n\r\n" + body);
			sock->disconnectFromHost();
		};

		if (code.isEmpty() && err.isEmpty()) { // например, запрос favicon
			respond("404 Not Found", "404");
			return;
		}

		respond("200 OK", T("YouTube.CloseTab"));
		server_->close();

		if (!err.isEmpty() || q.queryItemValue("state") != state_) {
			emit authFailed(err.isEmpty() ? QStringLiteral("state mismatch") : err);
			return;
		}

		QUrlQuery b;
		b.addQueryItem("client_id", clientId_);
		b.addQueryItem("client_secret", clientSecret_);
		b.addQueryItem("code", code);
		b.addQueryItem("code_verifier", verifier_);
		b.addQueryItem("redirect_uri", redirectUri_);
		b.addQueryItem("grant_type", "authorization_code");

		postToken(b, [this](const QJsonObject &o, const QString &error) {
			if (!error.isEmpty()) {
				emit authFailed(error);
				return;
			}
			applyToken(o);
			emit authChanged();
		});
	});
}

void YouTubeClient::postToken(const QUrlQuery &body,
			      std::function<void(const QJsonObject &, const QString &)> cb)
{
	QNetworkRequest req{QUrl(kTokenUrl)};
	req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
	req.setTransferTimeout(30000);

	QNetworkReply *r = nam_.post(req, body.query(QUrl::FullyEncoded).toUtf8());
	connect(r, &QNetworkReply::finished, this, [r, cb] {
		r->deleteLater();
		const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
		if (r->error() != QNetworkReply::NoError || o.contains("error")) {
			QString msg = o.value("error_description").toString();
			if (msg.isEmpty())
				msg = o.value("error").toString();
			if (msg.isEmpty())
				msg = r->errorString();
			cb(QJsonObject(), msg);
			return;
		}
		cb(o, QString());
	});
}

void YouTubeClient::applyToken(const QJsonObject &o)
{
	accessToken_ = o.value("access_token").toString();
	expiresAt_ = QDateTime::currentSecsSinceEpoch() + o.value("expires_in").toInt(3600) - 60;
	const QString rt = o.value("refresh_token").toString();
	if (!rt.isEmpty())
		refreshToken_ = rt;
	save();
}

void YouTubeClient::ensureAccessToken(std::function<void(bool, const QString &)> cb)
{
	if (!accessToken_.isEmpty() && QDateTime::currentSecsSinceEpoch() < expiresAt_) {
		cb(true, QString());
		return;
	}
	if (refreshToken_.isEmpty()) {
		cb(false, T("YouTube.NeedSignIn"));
		return;
	}

	QUrlQuery b;
	b.addQueryItem("client_id", clientId_);
	b.addQueryItem("client_secret", clientSecret_);
	b.addQueryItem("refresh_token", refreshToken_);
	b.addQueryItem("grant_type", "refresh_token");

	postToken(b, [this, cb](const QJsonObject &o, const QString &err) {
		if (!err.isEmpty()) {
			cb(false, err);
			return;
		}
		applyToken(o);
		cb(true, QString());
	});
}

void YouTubeClient::signOut()
{
	if (!refreshToken_.isEmpty()) { // best-effort отзыв токена
		QNetworkRequest req{QUrl("https://oauth2.googleapis.com/revoke")};
		req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
		QNetworkReply *r = nam_.post(req, "token=" + QUrl::toPercentEncoding(refreshToken_));
		connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
	}
	refreshToken_.clear();
	accessToken_.clear();
	expiresAt_ = 0;
	save();
	emit authChanged();
}

void YouTubeClient::fail(const QString &err)
{
	uploading_ = false;
	emit uploadFailed(err);
}

void YouTubeClient::upload(const QString &file, const QString &title, const QString &description,
			   const QString &privacy)
{
	if (uploading_)
		return;
	if (!QFileInfo::exists(file)) {
		emit uploadFailed(T("YouTube.FileOpenFailed"));
		return;
	}

	uploading_ = true;
	cancelled_ = false;
	emit status(T("YouTube.Authorizing"));

	ensureAccessToken([this, file, title, description, privacy](bool ok, const QString &err) {
		if (!ok) {
			fail(err);
			return;
		}
		startSession(file, title, description, privacy);
	});
}

void YouTubeClient::startSession(const QString &file, const QString &title, const QString &desc,
				 const QString &privacy)
{
	if (cancelled_) {
		fail(T("YouTube.Cancelled"));
		return;
	}
	emit status(T("YouTube.Starting"));

	QString cleanTitle = title;
	cleanTitle.remove('<').remove('>');

	QJsonObject snippet;
	snippet["title"] = cleanTitle.left(100);
	snippet["description"] = desc;
	snippet["categoryId"] = "20"; // Gaming

	QJsonObject st;
	st["privacyStatus"] = privacy;
	st["selfDeclaredMadeForKids"] = false;

	QJsonObject body;
	body["snippet"] = snippet;
	body["status"] = st;

	QNetworkRequest req{QUrl("https://www.googleapis.com/upload/youtube/v3/videos"
				 "?uploadType=resumable&part=snippet,status")};
	req.setRawHeader("Authorization", "Bearer " + accessToken_.toUtf8());
	req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json; charset=UTF-8");
	req.setRawHeader("X-Upload-Content-Length", QByteArray::number(QFileInfo(file).size()));
	req.setRawHeader("X-Upload-Content-Type", "video/*");

	reply_ = nam_.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
	connect(reply_, &QNetworkReply::finished, this, [this, file] {
		QNetworkReply *r = reply_;
		reply_ = nullptr;
		r->deleteLater();
		const QByteArray data = r->readAll();

		if (cancelled_) {
			fail(T("YouTube.Cancelled"));
			return;
		}
		if (r->error() != QNetworkReply::NoError) {
			fail(ErrorText(r, data));
			return;
		}
		const QUrl loc = r->header(QNetworkRequest::LocationHeader).toUrl();
		if (!loc.isValid()) {
			fail(T("YouTube.NoSession"));
			return;
		}
		sendFile(file, loc);
	});
}

void YouTubeClient::sendFile(const QString &file, const QUrl &sessionUrl)
{
	auto *f = new QFile(file);
	if (!f->open(QIODevice::ReadOnly)) {
		delete f;
		fail(T("YouTube.FileOpenFailed"));
		return;
	}
	emit status(T("YouTube.Uploading"));

	QNetworkRequest req(sessionUrl);
	req.setHeader(QNetworkRequest::ContentTypeHeader, "video/*");
	req.setHeader(QNetworkRequest::ContentLengthHeader, f->size());
	req.setTransferTimeout(120000);

	reply_ = nam_.put(req, f);
	f->setParent(reply_);

	connect(reply_, &QNetworkReply::uploadProgress, this, &YouTubeClient::progress);
	connect(reply_, &QNetworkReply::finished, this, [this] {
		QNetworkReply *r = reply_;
		reply_ = nullptr;
		r->deleteLater();
		const QByteArray data = r->readAll();

		if (cancelled_) {
			fail(T("YouTube.Cancelled"));
			return;
		}
		if (r->error() != QNetworkReply::NoError) {
			fail(ErrorText(r, data));
			return;
		}
		const QString id = QJsonDocument::fromJson(data).object().value("id").toString();
		uploading_ = false;
		emit uploaded(id);
	});
}

void YouTubeClient::cancel()
{
	cancelled_ = true;
	if (reply_)
		reply_->abort();
}

/* ====================== Диалог настроек ====================== */

YouTubeSettingsDialog::YouTubeSettingsDialog(YouTubeClient *yt, QWidget *parent)
	: QDialog(parent), yt_(yt)
{
	setWindowTitle(T("YouTube.Settings"));
	setMinimumWidth(500);

	auto *help = new QLabel(T("YouTube.SetupHelp"));
	help->setTextFormat(Qt::RichText);
	help->setWordWrap(true);
	help->setOpenExternalLinks(true);

	idEdit_ = new QLineEdit(yt_->clientId());
	secretEdit_ = new QLineEdit(yt_->clientSecret());
	secretEdit_->setEchoMode(QLineEdit::Password);

	auto *form = new QFormLayout;
	form->addRow("Client ID", idEdit_);
	form->addRow("Client secret", secretEdit_);

	state_ = new QLabel;
	state_->setWordWrap(true);
	signInBtn_ = new QPushButton(T("YouTube.SignIn"));
	signOutBtn_ = new QPushButton(T("YouTube.SignOut"));
	auto *closeBtn = new QPushButton(T("YouTube.Close"));

	auto *btns = new QHBoxLayout;
	btns->addWidget(signInBtn_);
	btns->addWidget(signOutBtn_);
	btns->addStretch();
	btns->addWidget(closeBtn);

	autoUploadBox_ = new QCheckBox(T("YouTube.AutoUpload"));
	autoUploadBox_->setChecked(yt_->autoUpload());
	autoPrivacy_ = new QComboBox;
	autoPrivacy_->addItem(T("YouTube.Private"), "private");
	autoPrivacy_->addItem(T("YouTube.Unlisted"), "unlisted");
	autoPrivacy_->addItem(T("YouTube.Public"), "public");
	const int pidx = autoPrivacy_->findData(yt_->autoPrivacy());
	if (pidx >= 0)
		autoPrivacy_->setCurrentIndex(pidx);
	autoDesc_ = new QLineEdit(yt_->autoDescription());

	auto *autoForm = new QFormLayout;
	autoForm->addRow(autoUploadBox_);
	autoForm->addRow(T("YouTube.Privacy"), autoPrivacy_);
	autoForm->addRow(T("YouTube.Description"), autoDesc_);

	auto *lay = new QVBoxLayout(this);
	lay->addWidget(help);
	lay->addLayout(form);
	lay->addWidget(state_);
	lay->addLayout(btns);
	lay->addSpacing(8);
	lay->addLayout(autoForm);

	connect(signInBtn_, &QPushButton::clicked, this, [this] {
		yt_->setCredentials(idEdit_->text().trimmed(), secretEdit_->text().trimmed());
		state_->setText(T("YouTube.WaitingBrowser"));
		yt_->signIn();
	});
	connect(signOutBtn_, &QPushButton::clicked, this, [this] { yt_->signOut(); });
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

	auto saveAuto = [this] {
		yt_->setAutoOptions(autoUploadBox_->isChecked(),
				    autoPrivacy_->currentData().toString(), autoDesc_->text());
	};
	connect(autoUploadBox_, &QCheckBox::toggled, this, saveAuto);
	connect(autoPrivacy_, &QComboBox::currentIndexChanged, this, saveAuto);
	connect(autoDesc_, &QLineEdit::textChanged, this, saveAuto);
	connect(yt_, &YouTubeClient::authChanged, this, [this] { refresh(); });
	connect(yt_, &YouTubeClient::authFailed, this,
		[this](const QString &e) { state_->setText(T("YouTube.AuthFailed") + ": " + e); });

	refresh();
}

void YouTubeSettingsDialog::refresh()
{
	state_->setText(yt_->isSignedIn() ? T("YouTube.SignedIn") : T("YouTube.NotSignedIn"));
	signOutBtn_->setEnabled(yt_->isSignedIn());
}

/* ====================== Диалог загрузки (очередь) ====================== */

YouTubeUploadDialog::YouTubeUploadDialog(YouTubeClient *yt, const QString &file, QWidget *parent)
	: YouTubeUploadDialog(yt, QStringList{file}, parent)
{
}

YouTubeUploadDialog::YouTubeUploadDialog(YouTubeClient *yt, const QStringList &files,
					 QWidget *parent)
	: QDialog(parent), yt_(yt), files_(files)
{
	setWindowTitle(T("YouTube.Title"));
	setMinimumWidth(520);

	titleEdit_ = new QLineEdit(files_.isEmpty() ? QString()
						    : QFileInfo(files_.first()).completeBaseName());
	titleEdit_->setMaxLength(100);

	descEdit_ = new QPlainTextEdit;
	descEdit_->setMinimumHeight(90);

	privacy_ = new QComboBox;
	privacy_->addItem(T("YouTube.Private"), "private");
	privacy_->addItem(T("YouTube.Unlisted"), "unlisted");
	privacy_->addItem(T("YouTube.Public"), "public");

	bar_ = new QProgressBar;
	bar_->setRange(0, 100);

	status_ = new QLabel;
	status_->setWordWrap(true);

	link_ = new QLabel;
	link_->setOpenExternalLinks(true);
	link_->setTextInteractionFlags(Qt::TextBrowserInteraction);

	QStringList names;
	for (const QString &f : files_)
		names << QFileInfo(f).fileName().toHtmlEscaped();
	fileList_ = new QLabel(names.join("<br>"));
	fileList_->setTextFormat(Qt::RichText);
	fileList_->setWordWrap(true);
	fileList_->setMaximumHeight(80);

	uploadBtn_ = new QPushButton(files_.size() > 1 ? T("YouTube.UploadAll") : T("YouTube.Upload"));
	closeBtn_ = new QPushButton(T("YouTube.Close"));

	auto *form = new QFormLayout;
	form->addRow(T("YouTube.VideoTitle"), titleEdit_);
	form->addRow(T("YouTube.Description"), descEdit_);
	form->addRow(T("YouTube.Privacy"), privacy_);
	form->addRow(T("YouTube.Files"), fileList_);

	auto *btns = new QHBoxLayout;
	btns->addStretch();
	btns->addWidget(uploadBtn_);
	btns->addWidget(closeBtn_);

	auto *lay = new QVBoxLayout(this);
	lay->addLayout(form);
	lay->addWidget(bar_);
	lay->addWidget(status_);
	lay->addWidget(link_);
	lay->addLayout(btns);

	connect(closeBtn_, &QPushButton::clicked, this, &QDialog::reject);

	connect(uploadBtn_, &QPushButton::clicked, this, [this] {
		const QString title = titleEdit_->text().trimmed();
		if (title.isEmpty())
			return;
		setEditable(false);
		bar_->setValue(0);
		links_.clear();
		index_ = -1;
		failed_ = 0;
		cancelled_ = false;
		startNext();
	});

	connect(yt_, &YouTubeClient::status, this, [this](const QString &s) {
		if (index_ >= 0)
			status_->setText(QString("[%1/%2] %3").arg(index_ + 1).arg(files_.size()).arg(s));
		else
			status_->setText(s);
	});
	connect(yt_, &YouTubeClient::progress, this, [this](qint64 sent, qint64 total) {
		if (total <= 0 || files_.isEmpty())
			return;
		const double done = double(index_) + double(sent) / double(total);
		bar_->setValue(int(done * 100.0 / files_.size()));
	});
	connect(yt_, &YouTubeClient::uploaded, this, [this](const QString &id) {
		if (cancelled_)
			return;
		const QString url = "https://youtu.be/" + id;
		links_ += QString("<a href=\"%1\">%1</a><br>").arg(url);
		link_->setText(links_);
		if (index_ + 1 < files_.size())
			startNext();
		else
			finishAll(false);
	});
	connect(yt_, &YouTubeClient::uploadFailed, this, [this](const QString &e) {
		if (cancelled_)
			return;
		++failed_;
		status_->setText(T("YouTube.Failed") + ": " + e);
		if (index_ + 1 < files_.size())
			startNext();
		else
			finishAll(false);
	});
}

QString YouTubeUploadDialog::titleForCurrent() const
{
	const QString entered = titleEdit_->text().trimmed();
	const QString firstBase =
		files_.isEmpty() ? QString() : QFileInfo(files_.first()).completeBaseName();
	const QString base = QFileInfo(files_.value(index_)).completeBaseName();
	if (files_.size() == 1)
		return entered.isEmpty() ? base : entered;
	if (entered.isEmpty() || entered == firstBase)
		return base;
	return QString("%1 (%2/%3)").arg(entered).arg(index_ + 1).arg(files_.size());
}

void YouTubeUploadDialog::setEditable(bool on)
{
	titleEdit_->setEnabled(on);
	descEdit_->setEnabled(on);
	privacy_->setEnabled(on);
	uploadBtn_->setEnabled(on);
}

void YouTubeUploadDialog::startNext()
{
	if (index_ + 1 >= files_.size())
		return;
	++index_;
	status_->setText(QString("[%1/%2] %3")
				.arg(index_ + 1)
				.arg(files_.size())
				.arg(QFileInfo(files_[index_]).fileName()));
	yt_->upload(files_[index_], titleForCurrent(), descEdit_->toPlainText(),
		    privacy_->currentData().toString());
}

void YouTubeUploadDialog::finishAll(bool cancelled)
{
	if (cancelled) {
		bar_->setValue(0);
		status_->setText(T("YouTube.Cancelled"));
	} else if (failed_ > 0) {
		bar_->setValue(100);
		status_->setText(T("YouTube.DoneWithErrors") + QString::number(failed_));
	} else {
		bar_->setValue(100);
		status_->setText(T("YouTube.Done"));
	}
	uploadBtn_->setVisible(false);
}

void YouTubeUploadDialog::reject()
{
	if (yt_->busy()) {
		if (QMessageBox::question(this, T("YouTube.Title"), T("YouTube.CancelConfirm")) !=
		    QMessageBox::Yes)
			return;
		cancelled_ = true;
		yt_->cancel();
		finishAll(true);
	}
	QDialog::reject();
}
