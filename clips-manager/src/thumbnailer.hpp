#pragma once
#include <QImage>
#include <QString>

struct VideoInfo {
	QImage thumb;
	qint64 durationMs = 0;
};

// Вызывать можно из любого потока. Пустой thumb = не удалось.
VideoInfo ExtractThumbnail(const QString &path, int targetWidth);
