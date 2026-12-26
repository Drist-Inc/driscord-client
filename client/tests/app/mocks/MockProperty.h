#pragma once

#define MOCK_PROPERTY(type, name, setter, signal, initial)                                                             \
public:                                                                                                                \
    type name() const { return name##_; }                                                                              \
    void setter(const type& value) {                                                                                   \
        name##_ = value;                                                                                               \
        emit signal();                                                                                                 \
    }                                                                                                                  \
                                                                                                                       \
private:                                                                                                               \
    type name##_ = initial;
