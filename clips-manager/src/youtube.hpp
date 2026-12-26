#pragma once
#include <QDialog>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QStringList>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkReply;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTcpServer;
class QUrlQuery;

/* ---------------- OAuth + resumable upload ---------------- */
class YouTubeClient : public QObject {
	Q_OBJECT
public:
	explicit YouTubeClient(QObject *parent = nullptr);

	bool isSignedIn() const { return !refreshToken_.isEmpty(); }
	bool busy() const { return uploading_; }
	QString clientId() const { return clientId_; }
	QString clientSecret() const { return clientSecret_; }
	void setCredentials(const QString &id, const QString &secret);

	bool autoUpload() const { return autoUpload_; }
	QString autoPrivacy() const { return autoPrivacy_; }
	QString autoDescription() const { return autoDescription_; }
	void setAutoOptions(bool enabled, const QString &privacy, const QString &description);

	void signIn();
	void signOut();

	void upload(const QString &file, const QString &title, const QString &description,
		    const QString &privacy);
	void cancel();

signals:
	void authChanged();
	void authFailed(const QString &error);
	void status(const QString &text);
	void progress(qint64 sent, qint64 total);
	void uploaded(const QString &videoId);
	void uploadFailed(const QString &error);

private:
	void load();
	void save() const;
	void onAuthConnection();
	void postToken(const QUrlQuery &body, std::function<void(const QJsonObject &, const QString &)> cb);
	void applyToken(const QJsonObject &o);
	void ensureAccessToken(std::function<void(bool, const QString &)> cb);
	void startSession(const QString &file, const QString &title, const QString &desc,
			  const QString &privacy);
	void sendFile(const QString &file, const QUrl &sessionUrl);
	void fail(const QString &err);

	QNetworkAccessManager nam_;
	QTcpServer *server_ = nullptr;
	QNetworkReply *reply_ = nullptr;

	QString clientId_, clientSecret_, refreshToken_, accessToken_;
	qint64 expiresAt_ = 0;
	QString verifier_, state_, redirectUri_;
	bool uploading_ = false;
	bool cancelled_ = false;

	bool autoUpload_ = false;
	QString autoPrivacy_ = "private";
	QString autoDescription_;
};

/* ---------------- Диалог настроек ---------------- */
class YouTubeSettingsDialog : public QDialog {
	Q_OBJECT
public:
	YouTubeSettingsDialog(YouTubeClient *yt, QWidget *parent);

private:
	void refresh();

	YouTubeClient *yt_;
	QLineEdit *idEdit_, *secretEdit_;
	QLabel *state_;
	QPushButton *signInBtn_, *signOutBtn_;
	QCheckBox *autoUploadBox_;
	QComboBox *autoPrivacy_;
	QLineEdit *autoDesc_;
};

/* ---------------- Диалог загрузки (поддерживает очередь файлов) ---------------- */
class YouTubeUploadDialog : public QDialog {
	Q_OBJECT
public:
	YouTubeUploadDialog(YouTubeClient *yt, const QStringList &files, QWidget *parent);
	YouTubeUploadDialog(YouTubeClient *yt, const QString &file, QWidget *parent);
	void reject() override;

private:
	void setEditable(bool on);
	void startNext();
	void finishAll(bool cancelled);
	QString titleForCurrent() const;

	YouTubeClient *yt_;
	QStringList files_;
	int index_ = -1;
	int failed_ = 0;
	bool cancelled_ = false;
	QString links_;

	QLineEdit *titleEdit_;
	QPlainTextEdit *descEdit_;
	QComboBox *privacy_;
	QProgressBar *bar_;
	QLabel *status_, *link_, *fileList_;
	QPushButton *uploadBtn_, *closeBtn_;
};
