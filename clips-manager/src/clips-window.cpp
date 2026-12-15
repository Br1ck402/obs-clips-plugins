#include "clips-window.hpp"
#include "common.hpp"
#include "youtube.hpp"
#include "video-player.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QShortcut>
#include <QSlider>
#include <QSplitter>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

static constexpr int kThumbW = 320;
static constexpr int kThumbH = 180;

enum ItemRole { RolePath = Qt::UserRole, RoleIsDir };

static QString FormatDuration(qint64 ms)
{
	const qint64 s = ms / 1000;
	const int h = int(s / 3600), m = int((s % 3600) / 60), sec = int(s % 60);
	if (h > 0)
		return QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 2, 10, QChar('0'));
	return QString("%1:%2").arg(m).arg(sec, 2, 10, QChar('0'));
}

ClipsWindow::ClipsWindow(QWidget *parent, Qt::WindowFlags flags) : QWidget(parent, flags)
{
	setWindowTitle(T("Clips.Title"));
	resize(1100, 700);

	filters_ = {"*.mp4", "*.mkv", "*.mov", "*.flv", "*.ts", "*.m4v", "*.webm", "*.avi"};
	pool_.setMaxThreadCount(2);
	yt_ = new YouTubeClient(this);

	/* иконки-заглушки (цвета берём из палитры = из темы OBS) */
	QPixmap ph(kThumbW, kThumbH);
	ph.fill(palette().color(QPalette::Mid));
	placeholder_ = QIcon(ph);

	QPixmap fp(kThumbW, kThumbH);
	fp.fill(palette().color(QPalette::Mid));
	{
		QPainter p(&fp);
		const QPixmap f = style()->standardIcon(QStyle::SP_DirIcon).pixmap(96, 96);
		p.drawPixmap((kThumbW - f.width()) / 2, (kThumbH - f.height()) / 2, f);
	}
	folderIcon_ = QIcon(fp);

	/* верхняя панель */
	upBtn_ = new QPushButton(style()->standardIcon(QStyle::SP_ArrowUp), T("Clips.Up"));
	auto *refreshBtn = new QPushButton(style()->standardIcon(QStyle::SP_BrowserReload), QString());
	refreshBtn->setToolTip(T("Clips.Refresh"));

	pathEdit_ = new QLineEdit;
	pathEdit_->setReadOnly(true);

	sortCombo_ = new QComboBox;
	sortCombo_->addItem(T("Clips.SortNewest"), NewestFirst);
	sortCombo_->addItem(T("Clips.SortOldest"), OldestFirst);
	sortCombo_->addItem(T("Clips.SortName"), NameAsc);
	sortCombo_->addItem(T("Clips.SortSize"), SizeDesc);

	searchEdit_ = new QLineEdit;
	searchEdit_->setPlaceholderText(T("Clips.Search"));
	searchEdit_->setClearButtonEnabled(true);
	searchEdit_->setMaximumWidth(220);

	auto *top = new QHBoxLayout;
	top->addWidget(upBtn_);
	top->addWidget(refreshBtn);
	top->addWidget(pathEdit_, 1);
	top->addWidget(sortCombo_);
	top->addWidget(searchEdit_);

	/* сетка */
	list_ = new QListWidget;
	list_->setViewMode(QListView::IconMode);
	list_->setResizeMode(QListView::Adjust);
	list_->setMovement(QListView::Static);
	list_->setIconSize(QSize(256, 144));
	list_->setGridSize(QSize(284, 220));
	list_->setWordWrap(true);
	list_->setTextElideMode(Qt::ElideMiddle);
	list_->setUniformItemSizes(true);
	list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
	list_->setContextMenuPolicy(Qt::CustomContextMenu);
	list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	/* встроенный плеер */
	player_ = new VideoPlayer(this);
	playBtn_ = new QPushButton(T("Clips.Play"));
	auto *stopBtn = new QPushButton(T("Clips.Stop"));
	seek_ = new QSlider(Qt::Horizontal);
	seek_->setRange(0, 1000);
	time_ = new QLabel("0:00 / 0:00");

	auto *playerBar = new QHBoxLayout;
	playerBar->addWidget(playBtn_);
	playerBar->addWidget(stopBtn);
	playerBar->addWidget(seek_, 1);
	playerBar->addWidget(time_);

	auto *playerPanel = new QWidget(this);
	auto *playerLay = new QVBoxLayout(playerPanel);
	playerLay->addWidget(player_, 1);
	playerLay->addLayout(playerBar);

	auto *split = new QSplitter(Qt::Vertical, this);
	split->addWidget(list_);
	split->addWidget(playerPanel);
	split->setSizes({420, 240});

	/* нижняя панель */
	status_ = new QLabel;
	auto *ytSettingsBtn = new QPushButton(T("Clips.YouTubeSettings"));
	ytBtn_ = new QPushButton(T("Clips.UploadYouTube"));
	ytBtn_->setEnabled(false);

	auto *bottom = new QHBoxLayout;
	bottom->addWidget(status_, 1);
	bottom->addWidget(ytSettingsBtn);
	bottom->addWidget(ytBtn_);

	auto *lay = new QVBoxLayout(this);
	lay->addLayout(top);
	lay->addWidget(split, 1);
	lay->addLayout(bottom);

	/* сигналы */
	connect(upBtn_, &QPushButton::clicked, this, [this] {
		QDir d(currentPath_);
		if (currentPath_ != rootPath_ && d.cdUp())
			navigate(d.absolutePath());
	});
	connect(refreshBtn, &QPushButton::clicked, this, [this] { reload(); });
	connect(sortCombo_, &QComboBox::currentIndexChanged, this, [this] { reload(); });
	connect(searchEdit_, &QLineEdit::textChanged, this, [this] { reload(); });

	connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
		const QString path = it->data(RolePath).toString();
		if (it->data(RoleIsDir).toBool())
			navigate(path);
		else
			playFile(path);
	});
	connect(list_, &QListWidget::customContextMenuRequested, this,
		[this](const QPoint &p) { showMenu(p); });
	connect(list_, &QListWidget::itemSelectionChanged, this, [this] {
		updateButtons();
		const auto sel = list_->selectedItems();
		if (sel.size() == 1 && !sel.first()->data(RoleIsDir).toBool()) {
			const QString path = sel.first()->data(RolePath).toString();
			if (path != player_->currentPath())
				player_->open(path); // предпросмотр выбранного клипа
		}
	});

	connect(playBtn_, &QPushButton::clicked, this, [this] { player_->toggle(); });
	connect(stopBtn, &QPushButton::clicked, this, [this] { player_->closeFile(); });
	connect(player_, &VideoPlayer::positionChanged, this, &ClipsWindow::updatePlayerUi);
	connect(player_, &VideoPlayer::stateChanged, this, [this](bool playing) {
		playBtn_->setText(playing ? T("Clips.Pause") : T("Clips.Play"));
	});
	connect(seek_, &QSlider::sliderMoved, this, [this](int value) {
		const qint64 dur = player_->durationMs();
		if (dur > 0)
			player_->seekMs(qint64(value) * dur / 1000);
	});
	connect(yt_, &YouTubeClient::uploaded, this, [this](const QString &) { processAutoUploads(); });
	connect(yt_, &YouTubeClient::uploadFailed, this, [this](const QString &) { processAutoUploads(); });

	connect(ytSettingsBtn, &QPushButton::clicked, this, [this] { openYouTubeSettings(); });
	connect(ytBtn_, &QPushButton::clicked, this, [this] {
		QStringList paths;
		for (QListWidgetItem *it : list_->selectedItems())
			if (!it->data(RoleIsDir).toBool())
				paths << it->data(RolePath).toString();
		uploadPaths(paths);
	});

	/* автообновление, когда OBS сохранил новый клип */
	refreshTimer_.setSingleShot(true);
	refreshTimer_.setInterval(800);
	connect(&refreshTimer_, &QTimer::timeout, this, [this] { refreshIfChanged(); });
	connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] { refreshTimer_.start(); });

	auto *del = new QShortcut(QKeySequence::Delete, list_);
	connect(del, &QShortcut::activated, this, [this] { deleteSelected(); });
	auto *f2 = new QShortcut(QKeySequence(Qt::Key_F2), list_);
	connect(f2, &QShortcut::activated, this, [this] {
		const auto sel = list_->selectedItems();
		if (sel.size() == 1 && !sel.first()->data(RoleIsDir).toBool())
			renamePath(sel.first()->data(RolePath).toString());
	});
}

ClipsWindow::~ClipsWindow()
{
	++generation_; // отменяем невыполненные задачи
	pool_.clear();
	pool_.waitForDone();
}

void ClipsWindow::setRootFolder(const QString &path)
{
	const QString clean = QDir::cleanPath(path);
	if (clean == rootPath_ && !currentPath_.isEmpty()) {
		refreshIfChanged();
		return;
	}
	rootPath_ = clean;
	QDir().mkpath(rootPath_);
	navigate(rootPath_);
}

void ClipsWindow::navigate(const QString &path)
{
	currentPath_ = QDir::cleanPath(path);
	pathEdit_->setText(QDir::toNativeSeparators(currentPath_));
	upBtn_->setEnabled(currentPath_ != rootPath_);

	if (!watcher_.directories().isEmpty())
		watcher_.removePaths(watcher_.directories());
	watcher_.addPath(currentPath_);

	reload();
}

QStringList ClipsWindow::listing() const
{
	QDir d(currentPath_);
	return d.entryList(QDir::Dirs | QDir::NoDotAndDotDot) + d.entryList(filters_, QDir::Files);
}

void ClipsWindow::refreshIfChanged()
{
	if (listing() != lastListing_)
		reload();
}

void ClipsWindow::reload()
{
	++generation_;
	list_->clear();
	itemByPath_.clear();
	lastListing_ = listing();

	const QString needle = searchEdit_->text().trimmed();
	auto match = [&](const QFileInfo &fi) {
		return needle.isEmpty() || fi.fileName().contains(needle, Qt::CaseInsensitive);
	};

	QDir dir(currentPath_);
	const QFileInfoList dirs =
		dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);
	QFileInfoList files = dir.entryInfoList(filters_, QDir::Files);

	const int mode = sortCombo_->currentData().toInt();
	std::stable_sort(files.begin(), files.end(), [mode](const QFileInfo &a, const QFileInfo &b) {
		switch (mode) {
		case OldestFirst:
			return a.lastModified() < b.lastModified();
		case NameAsc:
			return QString::compare(a.fileName(), b.fileName(), Qt::CaseInsensitive) < 0;
		case SizeDesc:
			return a.size() > b.size();
		default:
			return a.lastModified() > b.lastModified();
		}
	});

	for (const QFileInfo &fi : dirs) {
		if (!match(fi))
			continue;
		auto *it = new QListWidgetItem(folderIcon_, fi.fileName());
		it->setData(RolePath, fi.absoluteFilePath());
		it->setData(RoleIsDir, true);
		it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
		list_->addItem(it);
	}

	int count = 0;
	const QLocale loc;
	for (const QFileInfo &fi : files) {
		if (!match(fi))
			continue;
		++count;
		auto *it = new QListWidgetItem(placeholder_,
					       fi.completeBaseName() + "\n" +
						       loc.toString(fi.lastModified(), QLocale::ShortFormat) +
						       "  •  " + loc.formattedDataSize(fi.size()));
		it->setToolTip(fi.fileName());
		it->setData(RolePath, fi.absoluteFilePath());
		it->setData(RoleIsDir, false);
		it->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
		list_->addItem(it);
		itemByPath_.insert(fi.absoluteFilePath(), it);
		requestThumb(fi, it);
	}

	status_->setText(T("Clips.Items") + " " + QString::number(count));
	updateButtons();
}

/* ------------------------- превью ------------------------- */

void ClipsWindow::requestThumb(const QFileInfo &fi, QListWidgetItem *item)
{
	const QString path = fi.absoluteFilePath();
	const QString key = QString("%1|%2|%3").arg(path).arg(fi.lastModified().toMSecsSinceEpoch()).arg(fi.size());

	const auto it = cache_.constFind(key);
	if (it != cache_.cend()) {
		item->setIcon(makeIcon(*it));
		return;
	}

	const int gen = generation_.load();
	pool_.start([this, path, key, gen] {
		if (gen != generation_.load())
			return; // список уже перестроен
		const VideoInfo vi = ExtractThumbnail(path, kThumbW);
		QMetaObject::invokeMethod(
			this, [this, path, key, gen, vi] { onThumb(path, key, gen, vi); }, Qt::QueuedConnection);
	});
}

void ClipsWindow::onThumb(const QString &path, const QString &key, int gen, const VideoInfo &vi)
{
	if (vi.thumb.isNull())
		return;

	if (cache_.size() > 300) // простая защита от разрастания памяти
		cache_.clear();
	cache_.insert(key, vi);

	if (gen != generation_.load())
		return;
	if (QListWidgetItem *item = itemByPath_.value(path, nullptr))
		item->setIcon(makeIcon(vi));
}

QIcon ClipsWindow::makeIcon(const VideoInfo &vi) const
{
	QPixmap canvas(kThumbW, kThumbH);
	canvas.fill(Qt::black);

	QPainter p(&canvas);
	p.setRenderHint(QPainter::SmoothPixmapTransform);
	const QImage img = vi.thumb.scaled(kThumbW, kThumbH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	p.drawImage((kThumbW - img.width()) / 2, (kThumbH - img.height()) / 2, img);

	if (vi.durationMs > 0) {
		const QString txt = FormatDuration(vi.durationMs);
		QFont f = font();
		f.setPixelSize(22);
		f.setBold(true);
		p.setFont(f);
		const QRect tr = QFontMetrics(f).boundingRect(txt).adjusted(-8, -3, 8, 3);
		const QRect box(kThumbW - tr.width() - 8, kThumbH - tr.height() - 8, tr.width(), tr.height());
		p.fillRect(box, QColor(0, 0, 0, 190));
		p.setPen(Qt::white);
		p.drawText(box, Qt::AlignCenter, txt);
	}
	p.end();
	return QIcon(canvas);
}

/* ------------------------- действия ------------------------- */

void ClipsWindow::updateButtons()
{
	const auto sel = list_->selectedItems();
	int files = 0;
	for (QListWidgetItem *it : sel)
		if (!it->data(RoleIsDir).toBool())
			++files;
	ytBtn_->setEnabled(files > 0);
	ytBtn_->setText(files > 1 ? T("Clips.UploadSelected") + QString(" (%1)").arg(files)
				  : T("Clips.UploadYouTube"));
}

void ClipsWindow::openPath(const QString &path, bool isDir)
{
	if (isDir)
		navigate(path);
	else
		QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void ClipsWindow::renamePath(const QString &path)
{
	const QFileInfo fi(path);
	bool ok = false;
	const QString name = QInputDialog::getText(this, T("Clips.Rename"), T("Clips.RenameLabel"),
						   QLineEdit::Normal, fi.fileName(), &ok)
				     .trimmed();
	if (!ok || name.isEmpty() || name == fi.fileName() || name.contains('/') || name.contains('\\'))
		return;

	if (!QFile::rename(path, fi.absolutePath() + "/" + name))
		QMessageBox::warning(this, T("Clips.Rename"), T("Clips.RenameFailed"));
	refreshTimer_.start();
}

void ClipsWindow::deleteSelected()
{
	QStringList paths;
	for (QListWidgetItem *it : list_->selectedItems())
		if (!it->data(RoleIsDir).toBool())
			paths << it->data(RolePath).toString();
	if (paths.isEmpty())
		return;

	if (QMessageBox::question(this, T("Clips.Delete"),
				  T("Clips.DeleteConfirm") + QString(" (%1)").arg(paths.size())) !=
	    QMessageBox::Yes)
		return;

	int failed = 0;
	for (const QString &p : paths)
		if (!QFile::moveToTrash(p))
			++failed;

	if (failed)
		QMessageBox::warning(this, T("Clips.Delete"), T("Clips.DeleteFailed") + QString(" (%1)").arg(failed));
	refreshTimer_.start();
}

void ClipsWindow::openYouTubeSettings()
{
	YouTubeSettingsDialog dlg(yt_, this);
	dlg.exec();
}

void ClipsWindow::playFile(const QString &path)
{
	player_->open(path);
	player_->play();
	updatePlayerUi(player_->positionMs(), player_->durationMs());
}

void ClipsWindow::updatePlayerUi(qint64 posMs, qint64 durationMs)
{
	if (durationMs > 0 && !seek_->isSliderDown()) {
		const QSignalBlocker blocker(seek_);
		seek_->setValue(int(posMs * 1000 / durationMs));
	}
	auto fmt = [](qint64 ms) {
		const int s = int(ms / 1000);
		return QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
	};
	time_->setText(fmt(posMs) + " / " + fmt(durationMs));
}

void ClipsWindow::uploadPaths(const QStringList &paths)
{
	if (paths.isEmpty())
		return;
	if (uploadDlg_) { // диалог уже открыт
		uploadDlg_->raise();
		uploadDlg_->activateWindow();
		return;
	}
	if (!yt_->isSignedIn()) {
		QMessageBox::information(this, T("YouTube.Title"), T("YouTube.NeedSignIn"));
		openYouTubeSettings();
		return;
	}
	uploadDlg_ = new YouTubeUploadDialog(yt_, paths, this);
	uploadDlg_->setAttribute(Qt::WA_DeleteOnClose);
	uploadDlg_->show();
}

void ClipsWindow::uploadReplay(const QString &path)
{
	if (!yt_->autoUpload() || !yt_->isSignedIn() || path.isEmpty())
		return;
	pendingUploads_ << path;
	processAutoUploads();
}

void ClipsWindow::processAutoUploads()
{
	if (uploadDlg_ || yt_->busy() || pendingUploads_.isEmpty())
		return;
	const QString path = pendingUploads_.takeFirst();
	status_->setText(T("Clips.AutoUpload") + ": " + QFileInfo(path).fileName());
	yt_->upload(path, QFileInfo(path).completeBaseName(), yt_->autoDescription(),
		    yt_->autoPrivacy());
}

void ClipsWindow::showMenu(const QPoint &pos)
{
	QListWidgetItem *item = list_->itemAt(pos);
	QMenu menu(this);

	if (item) {
		if (!item->isSelected())
			list_->setCurrentItem(item);

		// копируем данные сразу: пока меню открыто, список может перестроиться
		const QString path = item->data(RolePath).toString();
		const bool isDir = item->data(RoleIsDir).toBool();

		menu.addAction(T("Clips.Open"), this, [this, path, isDir] { openPath(path, isDir); });
		if (!isDir) {
			menu.addAction(T("Clips.Play"), this, [this, path] { playFile(path); });
			menu.addAction(T("Clips.UploadYouTube"), this,
				       [this, path] { uploadPaths(QStringList{path}); });
			menu.addAction(T("Clips.Rename"), this, [this, path] { renamePath(path); });
		}
		menu.addAction(T("Clips.CopyPath"), this, [path] {
			QApplication::clipboard()->setText(QDir::toNativeSeparators(path));
		});
		if (!isDir) {
			menu.addSeparator();
			menu.addAction(T("Clips.Delete"), this, [this] { deleteSelected(); });
		}
		int fileCount = 0;
		for (QListWidgetItem *it : list_->selectedItems())
			if (!it->data(RoleIsDir).toBool())
				++fileCount;
		if (fileCount > 1) {
			menu.addSeparator();
			menu.addAction(T("Clips.UploadSelected"), this, [this] {
				QStringList paths;
				for (QListWidgetItem *it : list_->selectedItems())
					if (!it->data(RoleIsDir).toBool())
						paths << it->data(RolePath).toString();
				uploadPaths(paths);
			});
		}
		menu.addSeparator();
	}

	menu.addAction(T("Clips.ShowInSystem"), this,
		       [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(currentPath_)); });
	menu.exec(list_->viewport()->mapToGlobal(pos));
}