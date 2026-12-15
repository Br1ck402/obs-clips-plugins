#pragma once

#include <QImage>
#include <QString>
#include <QTimer>
#include <QWidget>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct SwsContext;

class QPaintEvent;

/* Небольшой видеоплеер для предпросмотра клипов. Видео декодируется
   через FFmpeg, audio не воспроизводится. */
class VideoPlayer : public QWidget {
	Q_OBJECT

public:
	explicit VideoPlayer(QWidget *parent = nullptr);
	~VideoPlayer() override;

	void open(const QString &path);
	void play();
	void pause();
	void toggle();
	void closeFile();
	bool isPlaying() const { return playing_; }
	bool hasVideo() const { return fmt_ != nullptr; }
	QString currentPath() const { return path_; }
	qint64 positionMs() const { return posMs_; }
	qint64 durationMs() const { return durationMs_; }
	void seekMs(qint64 ms);

signals:
	void stateChanged(bool playing);
	void positionChanged(qint64 posMs, qint64 durationMs);
	void playbackFinished();
	void error(const QString &message);

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	void decodeFrame();
	void tick();
	void recreateScaler(int w, int h, int format);

	AVFormatContext *fmt_ = nullptr;
	AVCodecContext *dec_ = nullptr;
	AVFrame *frame_ = nullptr;
	SwsContext *sws_ = nullptr;
	int stream_ = -1;
	int swW_ = 0, swH_ = 0, swFmt_ = -1;
	double fps_ = 30.0;
	qint64 durationMs_ = 0;
	qint64 posMs_ = 0;
	QString path_;
	QImage image_;
	QTimer timer_;
	bool playing_ = false;
	bool eof_ = false;
};
