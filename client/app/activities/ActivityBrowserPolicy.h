#pragma once

#include "api/gen/schemas.hpp"

#include <QString>
#include <QUrl>

bool trustedActivityLaunch(const handlers::ActivityLaunch& launch, const QUrl& apiOrigin, bool allowLocal);
bool activityNavigationAllowed(const QUrl& target, const handlers::ActivityLaunch& launch, bool mainFrame);
bool activityFullscreenAllowed(const QUrl& origin, const handlers::ActivityLaunch& launch);
bool activityFullscreenResponseAllowed(const QString& permissionsPolicy);
QString activityParticipantAvatar(const QString& avatar, handlers::UserId userId, const QUrl& apiOrigin);
QString activityIconUrl(const QString& icon, const QUrl& apiOrigin);
QString activityDiagnosticText(QString value);
QString activityPreviewCaptureSource(int maxWidth, int maxHeight, int quality);
QString
activityCefMediaCaptureSource(const QString& navigation, const QString& request, qint64 revision, bool previewWanted);
