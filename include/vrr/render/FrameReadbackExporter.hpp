#pragma once

#include <string>

#include "vrr/render/Dx12Context.hpp"

namespace vrr::render {

class FrameReadbackExporter {
public:
    // Copies the current back buffer (which must be in RENDER_TARGET state and have been drawn
    // in the command list for this frame) to a readback buffer and writes a PNG via WIC.
    // The caller is responsible for waiting/closing the command list; this function submits
    // its own copy command list and waits for the GPU.
    static bool ExportBackBufferToPng(Dx12Context& ctx, const std::string& outputPath, std::string* outError = nullptr);
};

} // namespace vrr::render
