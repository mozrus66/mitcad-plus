// SPDX-License-Identifier: MIT
#pragma once

namespace mitcad {

class MainWindow;

// Native plugin operation: repair a mesh and convert it to a solid.
void registerMeshToSolid(MainWindow* window);
void runMeshToSolid(MainWindow* window);

} // namespace mitcad
