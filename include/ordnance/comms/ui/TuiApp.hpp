/**
 * @file        include/ordnance/comms/ui/TuiApp.hpp
 * @brief       FTXUI reactive terminal interface class declaration for headless/SSH nodes.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Declares TuiApp for Raspberry Pi 5 field consoles, SSH sessions, and TTY fallback
 * when no graphical display session is active.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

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
