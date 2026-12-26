#include "video-player.hpp"

#include <algorithm>

#include <QPainter>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

VideoPlayer::VideoPlayer(QWidget *parent) : QWidget(parent)
{
	setMinimumHeight(160);
	setAutoFillBackground(true);
	QPalette p = palette();
	p.setColor(QPalette::Window, Qt::black);
	setPalette(p);

	connect(&timer_, &QTimer::timeout, this, &VideoPlayer::tick);
}

VideoPlayer::~VideoPlayer()
{
	closeFile();
}

void VideoPlayer::recreateScaler(int w, int h, int format)
{
	if (sws_ && swW_ == w && swH_ == h && swFmt_ == format)
		return;
	if (sws_) {
		sws_freeContext(sws_);
		sws_ = nullptr;
	}
	sws_ = sws_getContext(w, h, (AVPixelFormat)format, w, h, AV_PIX_FMT_RGB24,
			      SWS_BILINEAR, nullptr, nullptr, nullptr);
	swW_ = w;
	swH_ = h;
	swFmt_ = format;
	if (image_.size() != QSize(w, h)) {
		image_ = QImage(w, h, QImage::Format_RGB888);
		image_.fill(Qt::black);
	}
}

void VideoPlayer::decodeFrame()
{
	if (!fmt_ || !dec_ || !frame_ || stream_ < 0)
		return;

	bool got = false;
	AVPacket *pkt = av_packet_alloc();
	if (!pkt)
		return;
	while (!got) {
		// сначала забираем уже готовые кадры из декодера
		int ret = avcodec_receive_frame(dec_, frame_);
		if (ret == 0) {
			got = true;
			break;
		}
		if (ret == AVERROR_EOF) {
			eof_ = true;
			break;
		}
		if (ret != AVERROR(EAGAIN))
			break;

		ret = av_read_frame(fmt_, pkt);
		if (ret < 0) {
			eof_ = true;
			break;
		}
		if (pkt->stream_index == stream_) {
			const int sret = avcodec_send_packet(dec_, pkt);
			if (sret < 0 && sret != AVERROR(EAGAIN))
				eof_ = true;
		}
		av_packet_unref(pkt);
	}
	av_packet_free(&pkt);

	if (!got && eof_) { // выжимаем остаток из декодера
		avcodec_send_packet(dec_, nullptr);
		got = avcodec_receive_frame(dec_, frame_) == 0;
	}
	if (!got)
		return;

	const AVStream *st = fmt_->streams[stream_];
	if (frame_->pts != AV_NOPTS_VALUE) {
		int64_t pts = frame_->pts;
		if (st->start_time != AV_NOPTS_VALUE)
			pts -= st->start_time;
		posMs_ = std::max<qint64>(0, av_rescale_q(pts, st->time_base, AV_TIME_BASE_Q) / 1000);
	}

	recreateScaler(frame_->width, frame_->height, frame_->format);
	if (!sws_ || image_.isNull())
		return;

	uint8_t *dst[1] = {(uint8_t *)image_.bits()};
	int dstStride[1] = {int(image_.bytesPerLine())};
	sws_scale(sws_, frame_->data, frame_->linesize, 0, frame_->height, dst, dstStride);
	update();
}

void VideoPlayer::tick()
{
	if (!playing_)
		return;
	decodeFrame();
	emit positionChanged(posMs_, durationMs_);
	if (eof_) {
		playing_ = false;
		timer_.stop();
		emit stateChanged(false);
		emit playbackFinished();
	}
}

void VideoPlayer::open(const QString &path)
{
	closeFile();
	posMs_ = 0;
	durationMs_ = 0;
	eof_ = false;

	if (avformat_open_input(&fmt_, path.toUtf8().constData(), nullptr, nullptr) < 0) {
		fmt_ = nullptr;
		emit error(tr("Could not open video file"));
		return;
	}
	if (avformat_find_stream_info(fmt_, nullptr) < 0) {
		closeFile();
		emit error(tr("Could not read video info"));
		return;
	}

	const AVCodec *codec = nullptr;
	stream_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
	if (stream_ < 0 || !codec) {
		closeFile();
		emit error(tr("No video stream found"));
		return;
	}

	dec_ = avcodec_alloc_context3(codec);
	if (!dec_ || avcodec_parameters_to_context(dec_, fmt_->streams[stream_]->codecpar) < 0) {
		closeFile();
		emit error(tr("Could not initialize decoder"));
		return;
	}
	dec_->pkt_timebase = fmt_->streams[stream_]->time_base;
	if (avcodec_open2(dec_, codec, nullptr) < 0) {
		closeFile();
		emit error(tr("Could not initialize decoder"));
		return;
	}

	frame_ = av_frame_alloc();
	if (!frame_) {
		closeFile();
		emit error(tr("Could not initialize decoder"));
		return;
	}
	path_ = path;
	const double fr = av_q2d(fmt_->streams[stream_]->avg_frame_rate);
	fps_ = (fr > 0.0 && fr < 240.0) ? fr : 30.0;
	if (fmt_->duration > 0 && fmt_->duration != AV_NOPTS_VALUE)
		durationMs_ = fmt_->duration / 1000;
	timer_.setInterval(std::max(1, int(1000.0 / fps_)));

	decodeFrame();
	emit positionChanged(posMs_, durationMs_);
}

void VideoPlayer::play()
{
	if (!fmt_ || playing_)
		return;
	if (eof_)
		seekMs(0);
	playing_ = true;
	timer_.start();
	emit stateChanged(true);
}

void VideoPlayer::pause()
{
	if (!playing_)
		return;
	playing_ = false;
	timer_.stop();
	emit stateChanged(false);
}

void VideoPlayer::toggle()
{
	if (playing_)
		pause();
	else
		play();
}

void VideoPlayer::closeFile()
{
	timer_.stop();
	playing_ = false;

	if (sws_) {
		sws_freeContext(sws_);
		sws_ = nullptr;
	}
	swW_ = swH_ = 0;
	swFmt_ = -1;
	if (frame_) {
		av_frame_free(&frame_);
		frame_ = nullptr;
	}
	if (dec_) {
		avcodec_free_context(&dec_);
		dec_ = nullptr;
	}
	if (fmt_) {
		avformat_close_input(&fmt_);
		fmt_ = nullptr;
	}
	stream_ = -1;
	posMs_ = 0;
	durationMs_ = 0;
	eof_ = false;
	path_.clear();
	image_ = QImage();
	emit stateChanged(false);
	update();
}

void VideoPlayer::seekMs(qint64 ms)
{
	if (!fmt_ || stream_ < 0 || !dec_)
		return;
	if (ms < 0)
		ms = 0;
	if (durationMs_ > 0 && ms > durationMs_)
		ms = durationMs_;
	int64_t ts = ms * 1000; // AV_TIME_BASE = 1 MHz
	const AVStream *st = fmt_->streams[stream_];
	if (st->start_time != AV_NOPTS_VALUE)
		ts += av_rescale_q(st->start_time, st->time_base, AV_TIME_BASE_Q);
	if (av_seek_frame(fmt_, -1, ts, AVSEEK_FLAG_BACKWARD) < 0)
		return;
	avcodec_flush_buffers(dec_);
	eof_ = false;
	posMs_ = ms;
	decodeFrame();
	emit positionChanged(posMs_, durationMs_);
}

void VideoPlayer::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	p.fillRect(rect(), Qt::black);
	if (image_.isNull())
		return;

	const QImage scaled = image_.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
	p.drawImage((width() - scaled.width()) / 2, (height() - scaled.height()) / 2, scaled);
}
