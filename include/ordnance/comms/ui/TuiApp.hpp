#pragma once

#include <memory>

#include "ordnance/comms/core/PaceRouter.hpp"

namespace ordnance::comms {

class TuiApp {
public:
    explicit TuiApp(std::shared_ptr<PaceRouter> router);
    ~TuiApp() = default;

    // Launches blocking FTXUI interactive terminal session; returns process exit code.
    int run();

private:
    std::shared_ptr<PaceRouter> router_;
};

}  // namespace ordnance::comms
