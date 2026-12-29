#include "api/retry.hpp"

#include "utils/log.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json/read.hpp>

#include <algorithm>
#include <optional>
#include <string_view>

namespace {
    using namespace driscord;
    using namespace driscord::api;

    struct HttpError {
        std::optional<rfl::Generic> detail;
        std::optional<rfl::Generic> code;
        std::optional<rfl::Generic> message;
    };

    std::string text_of(const std::optional<rfl::Generic>& value) {
        if (!value) {
            return {};
        }
        const auto text = value->to_string();
        return text ? *text : std::string();
    }

    char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

    std::string legacy_code(std::string_view detail) {
        // A server older than error codes sends only its English detail; these
        // are the details the client branches on.
        if (detail == "Server username already taken") {
            return "server_username_taken";
        }
        if (detail == "Active voice participation required") {
            return "voice_participation_required";
        }
        if (!std::ranges::search(detail, std::string_view("quota"), {}, lower).empty()) {
            return "upload_quota_exceeded";
        }
        return {};
    }

    Failure answered(Fault fault, std::optional<int> status, const std::string& body) {
        const auto error = rfl::json::read<HttpError>(body);
        if (!error) {
            return Failure{.fault = fault, .status = status, .detail = {}};
        }
        const auto detail = text_of(error->detail);
        auto code = text_of(error->code);
        auto message = text_of(error->message);
        return Failure{
            .fault = fault,
            .status = status,
            .detail = detail,
            .code = code.empty() ? legacy_code(detail) : std::move(code),
            .message = message.empty() ? detail : std::move(message),
        };
    }

    bool carried_token(Sent sent) {
        switch (sent) {
            case Sent::Anonymous:
                return false;
            case Sent::Token:
                return true;
        }
        LOG_ERROR() << "API reply: unknown credentials sent " << static_cast<int>(sent);
        return false;
    }

    bool first_attempt(Attempt attempt) {
        switch (attempt) {
            case Attempt::First:
                return true;
            case Attempt::Again:
                return false;
        }
        LOG_ERROR() << "API reply: unknown attempt " << static_cast<int>(attempt);
        return false;
    }
} // namespace

namespace driscord::api {

    std::string_view to_string(Fault fault) {
        switch (fault) {
            case Fault::Offline:
                return "offline";
            case Fault::Unauthorized:
                return "unauthorized";
            case Fault::Forbidden:
                return "forbidden";
            case Fault::NotFound:
                return "not found";
            case Fault::Conflict:
                return "conflict";
            case Fault::Refused:
                return "refused";
            case Fault::ServerFailed:
                return "server failed";
            case Fault::NotJson:
                return "not JSON";
            case Fault::Malformed:
                return "malformed";
        }
        LOG_ERROR() << "API reply: unknown fault " << static_cast<int>(fault);
        return "unknown";
    }

    std::optional<Fault> status_fault(int status) noexcept {
        if (status >= 200 && status < 300) {
            return std::nullopt;
        }
        switch (status) {
            case 401:
                return Fault::Unauthorized;
            case 403:
                return Fault::Forbidden;
            case 404:
                return Fault::NotFound;
            case 409:
                return Fault::Conflict;
        }
        if (status >= 400 && status < 500) {
            return Fault::Refused;
        }
        if (status >= 500 && status < 600) {
            return Fault::ServerFailed;
        }
        return Fault::Malformed;
    }

    std::optional<Failure> failure_of(const Reply& reply) {
        if (reply.failure)
            return reply.failure;
        if (!reply.status) {
            return Failure{.fault = Fault::Offline, .status = std::nullopt, .detail = {}};
        }
        const auto fault = status_fault(*reply.status);
        if (!fault) {
            return std::nullopt;
        }
        auto failure = answered(*fault, reply.status, reply.body);
        if (reply.status == 408 && failure.code.empty())
            failure.code = "request_timeout";
        failure.retry_after = reply.retry_after;
        return failure;
    }

    bool refused_credentials(Fault fault) {
        switch (fault) {
            case Fault::Unauthorized:
            case Fault::Forbidden:
                return true;
            case Fault::Offline:
            case Fault::NotFound:
            case Fault::Conflict:
            case Fault::Refused:
            case Fault::ServerFailed:
            case Fault::NotJson:
            case Fault::Malformed:
                return false;
        }
        LOG_ERROR() << "API reply: unknown fault " << static_cast<int>(fault);
        return false;
    }

    bool unreadable(Fault fault) {
        switch (fault) {
            case Fault::NotJson:
            case Fault::Malformed:
                return true;
            case Fault::Offline:
            case Fault::Unauthorized:
            case Fault::Forbidden:
            case Fault::NotFound:
            case Fault::Conflict:
            case Fault::Refused:
            case Fault::ServerFailed:
                return false;
        }
        LOG_ERROR() << "API reply: unknown fault " << static_cast<int>(fault);
        return false;
    }

    Next after_reply(std::optional<int> status, Sent sent, Attempt attempt, TokenNow token) {
        if (status != 401 || !carried_token(sent) || !first_attempt(attempt)) {
            return Next::Deliver;
        }
        switch (token) {
            case TokenNow::None:
                return Next::Deliver;
            case TokenNow::Same:
                return Next::RefreshThenSendAgain;
            case TokenNow::Replaced:
                return Next::SendAgain;
        }
        LOG_ERROR() << "API reply: unknown token state " << static_cast<int>(token);
        return Next::Deliver;
    }

} // namespace driscord::api
