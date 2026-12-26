#include "thumbnailer.hpp"

#include <algorithm>
#include <memory>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

namespace {

struct FmtDel {
	void operator()(AVFormatContext *p) const { avformat_close_input(&p); }
};
struct CodecDel {
	void operator()(AVCodecContext *p) const { avcodec_free_context(&p); }
};
struct FrameDel {
	void operator()(AVFrame *p) const { av_frame_free(&p); }
};
struct SwsDel {
	void operator()(SwsContext *p) const { sws_freeContext(p); }
};

bool DecodeFrame(AVFormatContext *fmt, AVCodecContext *dec, int streamIdx, AVFrame *frame)
{
	AVPacket *pkt = av_packet_alloc();
	if (!pkt)
		return false;
	bool got = false;

	while (!got) {
		int ret = avcodec_receive_frame(dec, frame);
		if (ret == 0) {
			got = true;
			break;
		}
		if (ret == AVERROR_EOF)
			break;
		if (ret != AVERROR(EAGAIN))
			break;

		ret = av_read_frame(fmt, pkt);
		if (ret < 0)
			break;
		if (pkt->stream_index == streamIdx) {
			const int sret = avcodec_send_packet(dec, pkt);
			if (sret < 0 && sret != AVERROR(EAGAIN))
				break;
		}
		av_packet_unref(pkt);
	}
	av_packet_free(&pkt);

	if (!got) { // короткий файл: выжимаем остаток из декодера
		avcodec_send_packet(dec, nullptr);
		got = avcodec_receive_frame(dec, frame) == 0;
	}
	return got;
}

} // namespace

VideoInfo ExtractThumbnail(const QString &path, int targetWidth)
{
	VideoInfo info;

	AVFormatContext *raw = nullptr;
	if (avformat_open_input(&raw, path.toUtf8().constData(), nullptr, nullptr) < 0)
		return info;
	std::unique_ptr<AVFormatContext, FmtDel> fmt(raw);

	if (avformat_find_stream_info(fmt.get(), nullptr) < 0)
		return info;

	if (fmt->duration > 0)
		info.durationMs = fmt->duration / (AV_TIME_BASE / 1000);

	const AVCodec *codec = nullptr;
	const int idx = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
	if (idx < 0 || !codec)
		return info;

	std::unique_ptr<AVCodecContext, CodecDel> dec(avcodec_alloc_context3(codec));
	if (!dec)
		return info;
	if (avcodec_parameters_to_context(dec.get(), fmt->streams[idx]->codecpar) < 0)
		return info;
	dec->pkt_timebase = fmt->streams[idx]->time_base;
	if (avcodec_open2(dec.get(), codec, nullptr) < 0)
		return info;

	std::unique_ptr<AVFrame, FrameDel> frame(av_frame_alloc());
	if (!frame)
		return info;

	bool ok = false;

	// Кадр с ~10% длительности (чтобы не попасть на чёрный экран в начале)
	if (fmt->duration > 0) {
		int64_t target = fmt->duration / 10;
		if (fmt->start_time != AV_NOPTS_VALUE)
			target += fmt->start_time;
		if (av_seek_frame(fmt.get(), -1, target, AVSEEK_FLAG_BACKWARD) >= 0) {
			avcodec_flush_buffers(dec.get());
			ok = DecodeFrame(fmt.get(), dec.get(), idx, frame.get());
		}
	}
	if (!ok) { // fallback: первый кадр
		av_seek_frame(fmt.get(), -1, 0, AVSEEK_FLAG_BACKWARD);
		avcodec_flush_buffers(dec.get());
		ok = DecodeFrame(fmt.get(), dec.get(), idx, frame.get());
	}
	if (!ok)
		return info;

	const int sw = frame->width, sh = frame->height;
	if (sw <= 0 || sh <= 0)
		return info;

	const int tw = targetWidth;
	const int th = std::max(2, tw * sh / sw);

	std::unique_ptr<SwsContext, SwsDel> sws(sws_getContext(sw, sh, (AVPixelFormat)frame->format, tw, th,
							       AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr,
							       nullptr, nullptr));
	if (!sws)
		return info;

	QImage img(tw, th, QImage::Format_RGB888);
	uint8_t *dst[1] = {img.bits()};
	int dstStride[1] = {(int)img.bytesPerLine()};
	sws_scale(sws.get(), frame->data, frame->linesize, 0, sh, dst, dstStride);

	info.thumb = img;
	return info;
}