#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringView>

QString processorName();
QJsonObject systemInfo();
bool isSoftwareRendererName(QStringView name);
bool softwareQuickBackendRequested();
bool hasOnlySoftwareDisplayAdapters();
