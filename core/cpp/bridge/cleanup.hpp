// SPDX-License-Identifier: MIT
#pragma once

// C++ half of core/ffi-kernel/src/kernel/cleanup.rs: merge co-surface faces
// and list fillet faces.

#include <memory>

#include "mitcad/geometry/shape.hpp"
#include "mitcad_bridge/kernel/cleanup.h"
#include "rust/cxx.h"

namespace mitcad::bridge {

struct FilletFaceData;

std::shared_ptr<geometry::Shape> unify_same_domain(const geometry::Shape& body);
rust::Vec<FilletFaceData> fillet_faces(const geometry::Shape& body);

} // namespace mitcad::bridge
