/**
 * @file        include/ordnance/comms/ui/GuiApp.hpp
 * @brief       Dear ImGui + SDL2/OpenGL3 desktop interface class declaration.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Declares GuiApp, sharing the live PaceRouter, EmconGuard, and SQLite3 Storage backend
 * with the TUI, CLI, and daemon execution modes.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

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
