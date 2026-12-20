#pragma once

#include "LiveHostGenerationV1.h"

namespace bw_generation_device7_v1 {

// Only the B237-pinned client with both weighted exports can offer this
// accessor. LiveHost also checks it against the exact mapped wrapper.
bw_live_metadata::GenerationBackendQuery weightedTerrainBackend() noexcept;

} // namespace bw_generation_device7_v1
