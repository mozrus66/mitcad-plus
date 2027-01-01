// SPDX-License-Identifier: MIT
#pragma once

namespace mitcad {

class MainWindow;

// Registers enabled plugin commands and the Plugins manager.
void registerPluginCommands(MainWindow* window);
void managePlugins(MainWindow* window);

} // namespace mitcad
