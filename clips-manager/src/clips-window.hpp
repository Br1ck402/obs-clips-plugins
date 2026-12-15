#pragma once
#include <QFileSystemWatcher>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QWidget>
#include <atomic>

#include "thumbnailer.hpp"

class QComboBox;
class QFileInfo;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QSlider;
class QSplitter;
class YouTubeClient;
class YouTubeUploadDialog;
class VideoPlayer;

class ClipsWindow : public QWidget {
	Q_OBJECT
public:
	enum SortMode { NewestFirst, OldestFirst, NameAsc, SizeDesc };

	explicit ClipsWindow(QWidget *parent = nullptr, Qt::WindowFlags flags = Qt::Window);
	~ClipsWindow() override;

	void setRootFolder(const QString &path);
	void uploadPaths(const QStringList &paths);
	void uploadReplay(const QString &path);

private:
	void navigate(const QString &path);
	void reload();
	void refreshIfChanged();
	QStringList listing() const;

	void requestThumb(const QFileInfo &fi, QListWidgetItem *item);
	void onThumb(const QString &path, const QString &key, int gen, const VideoInfo &vi);
	QIcon makeIcon(const VideoInfo &vi) const;

	void playFile(const QString &path);
	void updatePlayerUi(qint64 posMs, qint64 durationMs);
	void processAutoUploads();

	void showMenu(const QPoint &pos);
	void openPath(const QString &path, bool isDir);
	void renamePath(const QString &path);
	void deleteSelected();
	void openYouTubeSettings();
	void updateButtons();

	QListWidget *list_ = nullptr;
	QLineEdit *pathEdit_ = nullptr;
	QLineEdit *searchEdit_ = nullptr;
	QComboBox *sortCombo_ = nullptr;
	QPushButton *upBtn_ = nullptr;
	QPushButton *ytBtn_ = nullptr;
	QPushButton *playBtn_ = nullptr;
	QSlider *seek_ = nullptr;
	QLabel *status_ = nullptr;
	QLabel *time_ = nullptr;

	VideoPlayer *player_ = nullptr;
	YouTubeClient *yt_ = nullptr;
	QPointer<YouTubeUploadDialog> uploadDlg_;
	QStringList pendingUploads_;

	QFileSystemWatcher watcher_;
	QTimer refreshTimer_;
	QStringList lastListing_;

	QThreadPool pool_;
	std::atomic<int> generation_{0};
	QHash<QString, VideoInfo> cache_;
	QHash<QString, QListWidgetItem *> itemByPath_;

	QIcon placeholder_, folderIcon_;
	QStringList filters_;
	QString rootPath_, currentPath_;
};
