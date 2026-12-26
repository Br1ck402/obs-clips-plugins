#include "video-player-window.hpp"
#include "common.hpp"
#include "video-player.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

static QString FormatTime(qint64 ms)
{
	const int s = int(ms / 1000);
	const int h = s / 3600;
	const int m = (s % 3600) / 60;
	const int sec = s % 60;
	if (h > 0)
		return QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(sec, 2, 10, QChar('0'));
	return QString("%1:%2").arg(m).arg(sec, 2, 10, QChar('0'));
}

VideoPlayerWindow::VideoPlayerWindow(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(T("Clips.Title"));
	resize(960, 620);
	setAttribute(Qt::WA_DeleteOnClose);

	player_ = new VideoPlayer(this);
	player_->setMinimumHeight(260);

	playBtn_ = new QPushButton(T("Clips.Play"));
	auto *stopBtn = new QPushButton(T("Clips.Stop"));
	seek_ = new QSlider(Qt::Horizontal);
	seek_->setRange(0, 1000);
	time_ = new QLabel("0:00 / 0:00");
	status_ = new QLabel;

	auto *bar = new QHBoxLayout;
	bar->addWidget(playBtn_);
	bar->addWidget(stopBtn);
	bar->addWidget(seek_, 1);
	bar->addWidget(time_);

	auto *lay = new QVBoxLayout(this);
	lay->addWidget(player_, 1);
	lay->addLayout(bar);
	lay->addWidget(status_);

	connect(playBtn_, &QPushButton::clicked, this, [this] { player_->toggle(); });
	connect(stopBtn, &QPushButton::clicked, this, [this] { player_->closeFile(); });
	connect(seek_, &QSlider::sliderMoved, this, [this](int value) {
		const qint64 dur = player_->durationMs();
		if (dur > 0)
			player_->seekMs(qint64(value) * dur / 1000);
	});
	connect(player_, &VideoPlayer::positionChanged, this, &VideoPlayerWindow::updateUi);
	connect(player_, &VideoPlayer::stateChanged, this, [this](bool playing) {
		playBtn_->setText(playing ? T("Clips.Pause") : T("Clips.Play"));
	});
	connect(player_, &VideoPlayer::error, this,
		[this](const QString &err) { status_->setText(err); });
}

void VideoPlayerWindow::openFile(const QString &path)
{
	setWindowTitle(QFileInfo(path).fileName());
	status_->clear();
	player_->open(path);
	player_->play();
	updateUi(player_->positionMs(), player_->durationMs());
	show();
	raise();
	activateWindow();
}

void VideoPlayerWindow::updateUi(qint64 posMs, qint64 durationMs)
{
	if (durationMs > 0 && !seek_->isSliderDown()) {
		const QSignalBlocker blocker(seek_);
		seek_->setValue(int(posMs * 1000 / durationMs));
	}
	time_->setText(FormatTime(posMs) + " / " + FormatTime(durationMs));
}

void VideoPlayerWindow::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Space) {
		player_->toggle();
		event->accept();
		return;
	}
	if (event->key() == Qt::Key_Escape) {
		close();
		event->accept();
		return;
	}
	if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
		const qint64 step = (event->key() == Qt::Key_Left) ? -5000 : 5000;
		player_->seekMs(player_->positionMs() + step);
		event->accept();
		return;
	}
	QDialog::keyPressEvent(event);
}
