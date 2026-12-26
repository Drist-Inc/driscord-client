#include "app/Notices.h"

Notices::Notices(QObject* parent)
    : QObject(parent) {}

QString Notices::errorText(const driscord::api::Failure& failure, const QString& action) {
    namespace api = driscord::api;
    QString reason = QString::fromStdString(failure.message);
    if (failure.code == "log_report_admin_missing")
        reason = tr("The admin account could not be found. Export the logs and contact support.");
    else if (failure.code == "log_report_admin_blocked")
        reason = tr("The admin account is blocked. Unblock it before sending logs.");
    else if (failure.code == "log_report_description_too_long")
        reason = tr("The problem description is too long. Shorten it and try again.");
    else if (failure.code == "log_report_busy")
        reason = tr("A log report is already being sent. Wait for it to finish.");
    else if (failure.code == "file_unreadable")
        reason = tr("The file could not be read. Check that it still exists and you have permission to open it.");
    else if (failure.code == "log_report_too_large" && reason.isEmpty())
        reason = tr("The log archive is too large. Export the logs and contact support.");
    else if (failure.code == "invite_required" && reason.isEmpty())
        reason = tr("Daily free registration limit reached. Enter an invite code to register.");
    if (reason.isEmpty()) {
        if (failure.code == "request_timeout")
            reason = tr("The request timed out. Check your connection and try again.");
        else if (failure.code == "host_not_found")
            reason = tr("The server address could not be found. Check your connection and server address.");
        else if (failure.code == "connection_refused")
            reason = tr("The server refused the connection. Try again later.");
        else if (failure.code == "secure_connection_failed")
            reason = tr("A secure connection could not be established. Check your device's date and time.");
        else if (failure.code == "file_write_failed")
            reason = tr("The file could not be saved. Check permissions and available disk space.");
        else if (failure.code == "client_busy")
            reason = tr("The app is busy processing server responses. Wait a moment and try again.");
    }
    if (reason.isEmpty()) {
        if (failure.status == 413)
            reason = tr("The file is too large for the server. Choose a smaller file.");
        else if (failure.status == 415)
            reason = tr("This file type is not supported. Choose another file.");
        else if (failure.status == 429)
            reason = tr("Too many requests. Wait a moment and try again.");
        else {
            switch (failure.fault) {
                case api::Fault::Offline:
                    reason = tr("Could not reach the server. Check your connection and try again.");
                    break;
                case api::Fault::Unauthorized:
                    reason = tr("Your session has ended. Sign in again.");
                    break;
                case api::Fault::Forbidden:
                    reason = tr("You do not have permission to perform this action.");
                    break;
                case api::Fault::NotFound:
                    reason = tr("This item is no longer available. Refresh and try again.");
                    break;
                case api::Fault::Conflict:
                    reason = tr("The data changed or conflicts with an existing item. Refresh and check your input.");
                    break;
                case api::Fault::Refused:
                    reason = tr("The server rejected this action. Check your input and permissions.");
                    break;
                case api::Fault::ServerFailed:
                    reason = tr("The server is temporarily unavailable. Try again later.");
                    break;
                case api::Fault::NotJson:
                case api::Fault::Malformed:
                    reason = tr("The server returned an unreadable response. Try again later.");
                    break;
            }
        }
    }
    if (action.isEmpty())
        return reason;
    return action.endsWith(u'.') ? action + u' ' + reason : tr("%1: %2").arg(action, reason);
}

void Notices::show(const driscord::api::Failure& failure, const QString& action) { show(errorText(failure, action)); }

void Notices::show(const QString& text) { set(text, Kind::Error); }

void Notices::inform(const QString& text) { set(text, Kind::Info); }

void Notices::set(const QString& text, Kind kind) {
    if (text == m_text && kind == m_kind)
        return;
    m_text = text;
    m_kind = kind;
    emit textChanged();
}

void Notices::dismiss() { show({}); }

QString Notices::text() const { return m_text; }

Notices::Kind Notices::kind() const { return m_kind; }
