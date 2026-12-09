#pragma once

#include <memory>

#include "ordnance/comms/core/PaceRouter.hpp"

namespace ordnance::comms {

class GuiApp {
public:
    explicit GuiApp(std::shared_ptr<PaceRouter> router);
    ~GuiApp() = default;

    // Launches blocking Dear ImGui + SDL2/OpenGL desktop interface; returns process exit code.
    int run();

private:
    std::shared_ptr<PaceRouter> router_;
};

}  // namespace ordnance::comms
