#pragma once

#include "api/request.hpp"
#include "api/retry.hpp"
#include "utils/id.hpp"
#include "utils/log.hpp"

#include <rfl/Generic.hpp>
#include <rfl/Literal.hpp>
#include <rfl/Result.hpp>
#include <rfl/json/read.hpp>
#include <rfl/json/write.hpp>
#include <rfl/parsing/Parent.hpp>
#include <rfl/parsing/Parser.hpp>
#include <rfl/parsing/schema/Type.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace driscord::api {

    template<class T>
    class Nullable {
    public:
        constexpr Nullable() noexcept = default;

        constexpr Nullable(std::nullopt_t) noexcept {}

        constexpr Nullable(std::optional<T> value)
            : value_(std::move(value)) {}

        template<class U = T>
            requires(!std::is_same_v<std::remove_cvref_t<U>, Nullable> &&
                     !std::is_same_v<std::remove_cvref_t<U>, std::nullopt_t> &&
                     !std::is_same_v<std::remove_cvref_t<U>, std::optional<T>> && std::is_constructible_v<T, U &&>)
        constexpr Nullable(U&& value)
            : value_(std::forward<U>(value)) {}

        [[nodiscard]] constexpr bool has_value() const noexcept { return value_.has_value(); }
        constexpr explicit operator bool() const noexcept { return value_.has_value(); }

        [[nodiscard]] constexpr const T& value() const& { return value_.value(); }
        [[nodiscard]] constexpr T& value() & { return value_.value(); }
        constexpr const T& operator*() const& noexcept { return *value_; }
        constexpr T& operator*() & noexcept { return *value_; }
        constexpr const T* operator->() const noexcept { return &*value_; }
        constexpr T* operator->() noexcept { return &*value_; }

        [[nodiscard]] constexpr const std::optional<T>& as_optional() const noexcept { return value_; }

        friend constexpr bool operator==(const Nullable&, const Nullable&) = default;

    private:
        std::optional<T> value_;
    };

    struct StringLimits {
        std::size_t min_length = 0;
        std::size_t max_length = std::numeric_limits<std::size_t>::max();
        std::size_t max_utf8_bytes = std::numeric_limits<std::size_t>::max();
        std::string_view pattern{};
        bool strip = false;
    };

    struct IntegerLimits {
        std::int64_t minimum = std::numeric_limits<std::int64_t>::min();
        std::int64_t maximum = std::numeric_limits<std::int64_t>::max();
    };

    struct ArrayLimits {
        std::size_t max_items = std::numeric_limits<std::size_t>::max();
    };

    template<class E>
    struct EnumNames;

    template<class E>
    concept SchemaEnum = std::is_enum_v<E> && requires {
        { EnumNames<E>::kSchema } -> std::convertible_to<std::string_view>;
        EnumNames<E>::kValues.size();
    };

    template<SchemaEnum E>
    [[nodiscard]] constexpr std::optional<E> from_string(std::string_view name) {
        for (const auto& [value, wire] : EnumNames<E>::kValues) {
            if (wire == name) {
                return value;
            }
        }
        return std::nullopt;
    }

    struct NoContent {
        std::optional<int> status{};
        std::optional<int> retry_after{};

        bool operator==(const NoContent&) const = default;
    };

    struct Binary {
        std::string bytes;
        bool operator==(const Binary&) const = default;
    };

    namespace detail {

        using Document = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

        Document read_document(std::string_view text);
        bool blank(std::string_view text);
        Failure unreadable(Fault fault, const Reply& reply);

    } // namespace detail

    template<class T>
    [[nodiscard]] std::expected<T, std::string> parse(std::string_view json) {
        const auto document = detail::read_document(json);
        if (!document) {
            return std::unexpected(std::string("not JSON"));
        }
        auto value = rfl::json::read<T>(rfl::json::InputVarType(yyjson_doc_get_root(document.get())));
        if (!value) {
            return std::unexpected(std::string(value.error().what()));
        }
        return std::move(*value);
    }

    template<class T>
    [[nodiscard]] std::expected<T, Failure> read(const Reply& reply) {
        if (auto failure = failure_of(reply)) {
            return std::unexpected(std::move(*failure));
        }
        if constexpr (std::is_same_v<T, NoContent>) {
            return NoContent{.status = reply.status, .retry_after = reply.retry_after};
        } else if constexpr (std::is_same_v<T, Binary>) {
            return Binary{.bytes = reply.body};
        } else {
            if (detail::blank(reply.body)) {
                return std::unexpected(detail::unreadable(Fault::Malformed, reply));
            }
            const auto document = detail::read_document(reply.body);
            if (!document) {
                return std::unexpected(detail::unreadable(Fault::NotJson, reply));
            }
            auto value = rfl::json::read<T>(rfl::json::InputVarType(yyjson_doc_get_root(document.get())));
            if (!value) {
                LOG_WARNING() << "API: unexpected reply: " << value.error().what();
                return std::unexpected(detail::unreadable(Fault::Malformed, reply));
            }
            return std::move(*value);
        }
    }

    template<class T>
    [[nodiscard]] std::string write(const T& value) {
        try {
            return rfl::json::write(value);
        } catch (const std::runtime_error&) {
            return rfl::json::write(value, YYJSON_WRITE_ALLOW_INVALID_UNICODE | YYJSON_WRITE_ESCAPE_UNICODE);
        }
    }

} // namespace driscord::api

namespace rfl {

    template<class Tag, class T>
    struct Reflector<driscord::Id<Tag, T>> {
        using ReflType = T;

        static driscord::Id<Tag, T> to(T value) { return {std::move(value)}; }

        static T from(const driscord::Id<Tag, T>& id) { return id.value; }
    };

    template<driscord::api::SchemaEnum E>
    struct Reflector<E> {
        using ReflType = std::string;

        static E to(const std::string& name) {
            if (const auto value = driscord::api::from_string<E>(name)) {
                return *value;
            }
            LOG_WARNING() << "API: unknown " << driscord::api::EnumNames<E>::kSchema << " '" << name << "'";
            return E::Unknown;
        }

        static std::string from(E value) {
            for (const auto& [known, wire] : driscord::api::EnumNames<E>::kValues) {
                if (known == value) {
                    return std::string(wire);
                }
            }
            LOG_ERROR() << "API: cannot write " << driscord::api::EnumNames<E>::kSchema << ' '
                        << static_cast<int>(value);
            return std::string(driscord::api::EnumNames<E>::kValues.front().second);
        }
    };

    template<class T>
    struct Reflector<driscord::api::Nullable<T>> {
        using ReflType = std::optional<T>;

        static driscord::api::Nullable<T> to(const std::optional<T>& value) { return value; }

        static std::optional<T> from(const driscord::api::Nullable<T>& value) { return value.as_optional(); }
    };

    namespace parsing {

        template<class R, class W, class T, class P>
            requires AreReaderAndWriter<R, W, std::optional<driscord::api::Nullable<T>>>
        struct Parser<R, W, std::optional<driscord::api::Nullable<T>>, P> {
            using InputVarType = typename R::InputVarType;
            using Value = std::optional<driscord::api::Nullable<T>>;

            static Result<Value> read(const R& r, const InputVarType& var) noexcept {
                if (r.is_empty(var)) {
                    return Value{driscord::api::Nullable<T>{}};
                }
                auto value = Parser<R, W, T, P>::read(r, var);
                if (!value) {
                    return error(value.error());
                }
                return Value{driscord::api::Nullable<T>{std::move(*value)}};
            }

            template<class ParentType>
            static void write(const W& w, const Value& value, const ParentType& parent) {
                if (value && *value) {
                    Parser<R, W, T, P>::write(w, **value, parent);
                } else {
                    Parent<W>::add_null(w, parent);
                }
            }

            static schema::Type to_schema(std::map<std::string, schema::Type>* definitions) {
                return schema::Type{
                    schema::Type::Optional{Ref<schema::Type>::make(Parser<R, W, T, P>::to_schema(definitions))}};
            }
        };

    } // namespace parsing

} // namespace rfl
