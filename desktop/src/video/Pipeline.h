// Display pipeline abstraction. The Renderer uploads each emulated frame into an index texture
// and hands it to the active IDisplayPipeline, which draws it into the default framebuffer.
//
//  * RawPipeline (Phase 1): one pass, palette lookup + nearest sampling.
//  * CrtPipeline (Phase 2): frame/blend/blur/display passes (RenderTarget + ShaderProgram from
//    GLUtil.h); add it in Renderer::selectPipeline(). Per-frame work goes in onNewFrame(), per-refresh
//    work in present(). If init() fails the Renderer keeps using RawPipeline.
#pragma once
#include <string>

#include "settings/CrtSettings.h"
#include "video/GL.h"

namespace zx {

struct Rect { float x = 0, y = 0, w = 0, h = 0; };

struct PipelineInit {
    std::string shaderDir;   // directory with *.glsl ("" = use embedded fallbacks)
    int srcW = 0, srcH = 0;  // index texture size
};

// The newest emulated frame.
struct FrameInfo {
    GLuint indexTex = 0;   // R8UI, srcW x srcH, row 0 = top
    uint64_t seq = 0;
    bool isNew = false;    // uploaded this refresh
    double timestamp = 0;  // presentation time stamp of this frame (audio-smoothed)
    double prevTimestamp = 0;
};

struct PresentParams {
    int fbW = 0, fbH = 0;  // framebuffer size in pixels
    Rect rect;             // picture rectangle, pixels, origin top-left
    double now = 0;        // seconds (nowSeconds())
    const float* palette = nullptr;   // 16 x RGBA, sRGB
    bool frameBlending = true;
    bool glare = true;
    const CRTSettings* crt = nullptr;   // CRT parameters for CrtPipeline (null for raw)
};

class IDisplayPipeline {
public:
    virtual ~IDisplayPipeline() = default;
    virtual const char* name() const = 0;
    virtual bool init(const PipelineInit& in, std::string& error) = 0;
    virtual void shutdown() = 0;
    // Draws into framebuffer 0 (already cleared to black; viewport = whole framebuffer).
    virtual void present(const FrameInfo& frame, const PresentParams& p) = 0;
    // The Renderer switched to another pipeline: drop temporal state (phosphor history etc.).
    virtual void deactivate() {}
};

}  // namespace zx
