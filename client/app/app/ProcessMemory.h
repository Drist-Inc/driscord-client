#pragma once

#include <QString>

#include <functional>
#include <memory>
#include <optional>

struct ProcessMemorySnapshot {
    std::optional<quint64> residentBytes;
    std::optional<quint64> peakResidentBytes;
    std::optional<quint64> virtualBytes;
    std::optional<quint64> threads;
};

void configureProcessMemory();
void trimProcessMemory();
[[nodiscard]] ProcessMemorySnapshot sampleProcessMemory();

class ProcessMemorySampler final {
public:
    ProcessMemorySampler();
    ~ProcessMemorySampler();

    ProcessMemorySampler(const ProcessMemorySampler&) = delete;
    ProcessMemorySampler& operator=(const ProcessMemorySampler&) = delete;

    QString sample();
    void sampleAsync(std::function<void(QString)> done);

private:
    struct State;

    static QString sampleState(State& state);

    std::shared_ptr<State> m_state;
};
