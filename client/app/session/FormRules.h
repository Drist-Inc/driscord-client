#pragma once
#include <QString>

#include "api/validation.hpp"

namespace form_rules {

    QString trimmed(const QString& text);

    bool accountReady(driscord::api::AccountForm form,
                      const QString& username,
                      const QString& email,
                      const QString& password,
                      const QString& invite);
    QString accountHint(driscord::api::AccountForm form,
                        const QString& username,
                        const QString& email,
                        const QString& password,
                        const QString& invite);

    bool validName(const QString& name);
    QString passwordChangeHint(const QString& current, const QString& replacement);

} // namespace form_rules
