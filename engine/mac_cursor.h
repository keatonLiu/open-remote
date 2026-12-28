#pragma once

#include <cstdint>

namespace openremote {

// Queries the current macOS system cursor visibility and maps its shape to StdCursorShape.
bool QueryMacCursorShape(uint8_t& out_visible, uint8_t& out_shape);

} // namespace openremote
