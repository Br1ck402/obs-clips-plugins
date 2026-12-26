#pragma once

#include <QDialog>
#include <QPointer>
#include <QString>

class QKeyEvent;
class QLabel;
class QPushButton;
class QSlider;
class VideoPlayer;

/* Отдельное окно просмотра клипа, открывается двойным кликом. */
class VideoPlayerWindow : public QDialog {
	Q_OBJECT

public:
	explicit VideoPlayerWindow(QWidget *parent = nullptr);
	void openFile(const QString &path);

protected:
	void keyPressEvent(QKeyEvent *event) override;

private:
	void updateUi(qint64 posMs, qint64 durationMs);

	VideoPlayer *player_ = nullptr;
	QPushButton *playBtn_ = nullptr;
	QSlider *seek_ = nullptr;
	QLabel *time_ = nullptr;
	QLabel *status_ = nullptr;
};
