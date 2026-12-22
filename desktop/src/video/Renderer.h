// OpenGL 3.3 core renderer (port of Video/Renderer.swift, raw path). Owns the index textures and
// the active display pipeline; ImGui is drawn by the App on top after Renderer::draw().
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "emu/FrameMailbox.h"
#include "settings/Settings.h"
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
    void setPalette(PaletteKind k);
    // CRT settings (preset Raw -> raw pipeline); also selects the palette. Set from DisplayModel.
    CRTSettings crt;
    void setCrt(const CRTSettings& s) { crt = s; setPalette(s.palette); }
    bool crtAvailable() const { return crtPipe_ != nullptr; }

    // Clears the framebuffer and draws the newest frame into the area below `topInset` pixels.
    void draw(int fbW, int fbH, int topInset);

    // Reads the default framebuffer (back buffer) as RGBA, top row first.
    bool readPixels(int w, int h, std::vector<uint8_t>& rgba);

    // Picture rectangle (letterboxed, aspect 1.0546 PAR) inside a w x h area at (0, y0).
    Rect displayRect(int w, int h, int y0 = 0) const;

    double displayFPS() const { return displayFPS_; }
    const std::string& shaderStatus() const { return shaderStatus_; }
    bool hasFrame() const { return haveFrame_; }

private:
    void selectPipeline();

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
    float palette_[64];
    PaletteKind paletteKind_ = PaletteKind::Ideal;
    std::string shaderStatus_ = "not initialised";

    double displayFPS_ = 0;
    int fpsCount_ = 0;
    double fpsStart_ = 0;
};

std::unique_ptr<IDisplayPipeline> makeRawPipeline();
std::unique_ptr<IDisplayPipeline> makeCrtPipeline();   // CrtPipeline.cpp

}  // namespace zx
