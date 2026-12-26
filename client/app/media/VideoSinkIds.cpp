#include "media/VideoSinks.h"

QString VideoSinks::cameraId(const QString& key) { return QStringLiteral("cam:") + key; }
