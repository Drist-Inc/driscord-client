#pragma once

#include "api/gateway/socket.hpp"
#include "api/gen/schemas.hpp"

#include <QByteArray>
#include <QList>
#include <QString>

#include <string>
#include <utility>

namespace test_support {

    class FakeGatewaySocket : public driscord::gateway::Socket {
    public:
        void open(const std::string& url, const std::string& bearer_token, Handlers handlers) override {
            urls.append(QString::fromStdString(url));
            tokens.append(QString::fromStdString(bearer_token));
            handlers_ = std::move(handlers);
            open_ = true;
        }

        void send(const std::string& text) override { sent.append(QByteArray::fromStdString(text)); }

        void close() override {
            open_ = false;
            handlers_ = {};
        }

        bool isOpen() const { return open_; }

        void closed(driscord::gateway::Closed reason = {}) {
            if (!open_)
                return;
            auto handlers = std::move(handlers_);
            open_ = false;
            handlers.on_closed(reason);
        }

        void frame(const std::string& text) {
            if (!open_)
                return;
            auto handlers = handlers_;
            handlers.on_message(text);
        }

        void frame(const handlers::ServerFrame& value) { frame(driscord::api::write(value)); }

        QList<QString> urls;
        QList<QString> tokens;
        QList<QByteArray> sent;

    private:
        Handlers handlers_;
        bool open_ = false;
    };

} // namespace test_support
