#pragma once

#include "../../core/input_switcher.h"
#include <memory>
#include <string_view>

namespace lg
{
class IntelIgcl
{
public:
    IntelIgcl();
    ~IntelIgcl();
    bool hasOutput(std::wstring_view display, std::wstring_view monitorInterface) const;
    SwitchResult send(std::wstring_view display, std::wstring_view monitorInterface,
                      const InputCommand &command) const;

private:
    struct Driver;
    std::unique_ptr<Driver> driver_;
};
} // namespace lg
