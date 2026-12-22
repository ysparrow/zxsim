// OpenGL 3.3 core renderer (port of Video/Renderer.swift). Owns the index textures, the palette,
// the skin and the active display pipeline; ImGui is drawn by the App on top after Renderer::draw().
#pragma once
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "emu/FrameMailbox.h"
#include "settings/Settings.h"
#include "settings/Skin.h"
#include "video/GLUtil.h"
#include "video/Pipeline.h"

namespace zx {

class Renderer {
public:
    explicit Renderer(FrameMailbox& mailbox);
    ~Renderer();

    // GL context must be current and zxgl::load() done.
    bool init();
    void shutdown();

    // Settings (set from App::applyPrefs).
    bool aspectCorrection = true;
    bool frameBlending = true;
    bool glare = true;
    // Source lines hidden at the top and at the bottom, per machine.
    std::array<int, kMachineCount> cropLines{};
    // Nominal refresh rate of the display, 0 = unknown (see FrameBlend).
    double displayHz = 0;
    // The television around the picture; "" or unknown: the picture fills the area.
    void setSkin(const std::string& id);
    void setPalette(PaletteKind k);
    // CRT settings (preset Raw -> raw pipeline); also selects the palette. Set from DisplayModel.
    CRTSettings crt;
    void setCrt(const CRTSettings& s) { crt = s; setPalette(s.palette); }
    bool crtAvailable() const { return crtPipe_ != nullptr; }

    // Clears the framebuffer and draws the newest frame into the area below `topInset` pixels.
    void draw(int fbW, int fbH, int topInset);

    // Reads the default framebuffer (back buffer) as RGBA, top row first.
    bool readPixels(int w, int h, std::vector<uint8_t>& rgba);

    // Picture rectangle inside a w x h area at (0, y0): letterboxed in the area or in the skin's glass.
    Rect displayRect(int w, int h, int y0 = 0) const;

    double displayFPS() const { return displayFPS_; }
    const std::string& shaderStatus() const { return shaderStatus_; }
    bool hasFrame() const { return haveFrame_; }

    // Testing aid: see IDisplayPipeline::decodeFrame.
    bool decodeFrame(const void* data, const FrameFormat& format, const FrameSignalPhase& phase, IDisplayPipeline::Decoded& out);

private:
    void selectPipeline();
    void setFormat(const FrameFormat& f);
    void upload(const void* data);
    void updatePalette();
    int cropY() const;
    PresentParams params(double now);
    void drawSkin(int fbW, int fbH, int topInset);
    Skin::Layout skinLayout(int w, int h, int y0) const;

    FrameMailbox& mailbox_;
    std::string shaderDir_;
    std::unique_ptr<IDisplayPipeline> raw_;
    std::unique_ptr<IDisplayPipeline> crtPipe_;   // null if crt.glsl failed to compile (raw is used)
    IDisplayPipeline* active_ = nullptr;   // Phase 2: CrtPipeline when available, else raw_

    GLuint idxTex_[3] = {0, 0, 0};
    int idxCursor_ = 0;
    uint64_t lastSeq_ = 0;
    double tsCur_ = 0, tsPrev_ = 0;
    bool haveFrame_ = false;
    FrameFormat format_;            // of the index textures; they are rebuilt when it changes
    FrameSignalPhase phase_;        // of the newest frame
    Texture2D paletteTex_;
    int paletteSize_ = 0;
    bool paletteDirty_ = true;
    ShaderProgram skinProg_;
    Texture2D skinTex_;             // empty: no skin (or it cannot be drawn)
    Skin skin_;
    std::string skinId_;
    FullscreenTriangle tri_;        // the empty VAO
    PaletteKind paletteKind_ = PaletteKind::Ideal;
    std::string shaderStatus_ = "not initialised";

    double displayFPS_ = 0;
    int fpsCount_ = 0;
    double fpsStart_ = 0;
};

std::unique_ptr<IDisplayPipeline> makeRawPipeline();
std::unique_ptr<IDisplayPipeline> makeCrtPipeline();   // CrtPipeline.cpp

}  // namespace zx
