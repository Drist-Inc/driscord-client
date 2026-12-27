#pragma once

#include <QString>
#include <QStringList>
#include <functional>

void configureCefActivities(int argc,
                            char* argv[],
                            void* sandboxInfo,
                            QString subprocessPath,
                            std::function<void(int)> exitProcess,
                            bool disableGpu = false);
void prepareCefActivities();
bool cefActivitiesReady();
QStringList cefActivityMemoryReports();
void startCefActivitySmokeTest(std::function<void(bool)> completed);
void shutdownCefActivities();
void prepareCefActivitiesMacApplication();
void terminateCefActivitiesMacApplication();
