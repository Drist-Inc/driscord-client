#pragma once

#include <QString>

// Select before constructing settings, caches or loggers. An empty name
// keeps the existing default profile; invalid names leave it unchanged.
bool selectLocalProfile(const QString& name);
