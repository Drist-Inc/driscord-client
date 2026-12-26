#include "storage/SecretStore.h"
#include <QUrl>

QString SecretStore::canonicalOrigin(const QString& text) {
    QUrl url(text);
    url.setScheme(url.scheme().toLower());
    url.setHost(url.host().toLower());
    if ((url.scheme() == QStringLiteral("https") && url.port() == 443) ||
        (url.scheme() == QStringLiteral("http") && url.port() == 80))
        url.setPort(-1);
    url.setPath({});
    url.setQuery({});
    url.setFragment({});
    url.setUserInfo({});
    return url.toString(QUrl::FullyEncoded);
}
