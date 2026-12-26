#pragma once
#include "api/spaces/session/resources.hpp"
#include <QObject>

class SpacesResourceCache final
    : public QObject
    , public driscord::spaces::ResourceCache {
public:
    explicit SpacesResourceCache(QObject* parent = nullptr);
    void inspect(std::vector<driscord::spaces::ResourceImage>,
                 std::function<void(std::expected<driscord::spaces::ResourceFiles, std::string>)>) override;
    void store(std::vector<driscord::spaces::ResourceBytes>,
               std::function<void(std::expected<driscord::spaces::ResourceFiles, std::string>)>) override;
    void pin(std::vector<std::string>) override;

private:
    struct State;
    std::shared_ptr<State> m_state;
};
