// CRT display pipeline (port of the CRT path in Video/Renderer.swift; shaders in shaders/crt.glsl).
// frame pass (per emulated frame) -> blend -> bloom blur -> display pass (per refresh).
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

#include "platform/Log.h"
#include "platform/Paths.h"
#include "video/FrameBlend.h"
#include "video/GLUtil.h"
#include "video/NesComposite.h"
#include "video/Renderer.h"

namespace zx {

namespace {

constexpr int kUniformFloats = 36;

class CrtPipeline : public IDisplayPipeline {
public:
    ~CrtPipeline() override { shutdown(); }
    const char* name() const override { return "crt"; }

    bool init(const PipelineInit& in, std::string& error) override {
        paths::Bytes b;
        if (in.shaderDir.empty() || !paths::readFile(in.shaderDir + "/crt.glsl", b)) {
            error = "crt.glsl not found";
            return false;
        }
        const std::string src(b.begin(), b.end());
        struct P { ShaderProgram* prog; const char* define; const char* extra = ""; };
        for (P p : {P{&frame_, "PASS_FRAME"}, P{&nesFrame_, "PASS_NES_FRAME"}, P{&blend_, "PASS_BLEND"}, P{&blur_, "PASS_BLUR"},
                    P{&display_, "PASS_DISPLAY"}, P{&wideDisplay_, "PASS_DISPLAY", "\n#define WIDE_BEAM 1"}}) {
            std::string err;
            if (!p.prog->build(src, std::string("#define ") + p.define + " 1" + p.extra, err)) {
                error = std::string(p.define) + ":\n" + err;
                return false;
            }
        }
        for (ShaderProgram* p : {&frame_, &nesFrame_, &blend_, &blur_, &display_, &wideDisplay_}) {
            GLuint idx = gl.GetUniformBlockIndex(p->id(), "Uniforms");
            if (idx != GL_INVALID_INDEX) gl.UniformBlockBinding(p->id(), idx, 0);   // unused block (blur) is fine
        }
        if (GLuint idx = gl.GetUniformBlockIndex(nesFrame_.id(), "NesParams"); idx != GL_INVALID_INDEX)
            gl.UniformBlockBinding(nesFrame_.id(), idx, 1);
        uBlendA_ = blend_.uniform("u_a"); uBlendB_ = blend_.uniform("u_b");
        uBlurSrc_ = blur_.uniform("u_src"); uBlurDir_ = blur_.uniform("u_dir");

        if (!setFormat(in.format)) { error = "RGBA16F render targets are not supported"; return false; }
        const float zero[4] = {0, 0, 0, 0};
        black_.create(1, 1, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, zero);
        gl.GenBuffers(1, &ubo_);
        gl.BindBuffer(GL_UNIFORM_BUFFER, ubo_);
        gl.BufferData(GL_UNIFORM_BUFFER, kUniformFloats * 4, nullptr, GL_DYNAMIC_DRAW);
        gl.GenBuffers(1, &nesUbo_);
        gl.BindBuffer(GL_UNIFORM_BUFFER, nesUbo_);
        gl.BufferData(GL_UNIFORM_BUFFER, nescomposite::kParamCount * 4, nullptr, GL_DYNAMIC_DRAW);
        tri_.init();
        if (gl.GetError() != GL_NO_ERROR) { error = "GL error during CRT init"; return false; }
        return true;
    }

    // New textures and no history.
    bool setFormat(const FrameFormat& f) override {
        W_ = f.width; H_ = f.height;
        hScale_ = f.kind == MachineKind::Nes ? 2 : 1;
        contentHz_ = 1 / f.frameSeconds;
        blending_ = true;
        phosCur_ = 0;
        deactivate();
        const int w = W_ * hScale_;
        bool ok = true;
        for (auto& t : phos_) ok &= t.create(w, H_, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST);
        ok &= blendTex_.create(w, H_, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);   // sampled bilinearly by the blur
        ok &= bloomA_.create(w / 2, H_ / 2, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
        ok &= bloomB_.create(w / 2, H_ / 2, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
        if (!ok) return false;
        // Offscreen targets start undefined: clear them once so no NaN can leak in.
        gl.Disable(GL_SCISSOR_TEST);
        gl.ClearColor(0, 0, 0, 1);
        for (RenderTarget* t : {&phos_[0], &phos_[1], &phos_[2], &blendTex_, &bloomA_, &bloomB_}) {
            t->bind();
            gl.Clear(GL_COLOR_BUFFER_BIT);
        }
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        return true;
    }

    void shutdown() override {
        for (ShaderProgram* p : {&frame_, &nesFrame_, &blend_, &blur_, &display_, &wideDisplay_}) p->reset();
        nesTables_.clear();
        for (auto& t : phos_) t.reset();
        blendTex_.reset(); bloomA_.reset(); bloomB_.reset(); black_.reset();
        if (ubo_) gl.DeleteBuffers(1, &ubo_);
        if (nesUbo_) gl.DeleteBuffers(1, &nesUbo_);
        ubo_ = nesUbo_ = 0;
        tri_.shutdown();
    }

    void deactivate() override { havePhos_ = false; havePrev_ = false; }

    void present(const FrameInfo& f, const PresentParams& p) override {
        if (!p.crt) return;
        const CRTSettings& s = *p.crt;
        const bool bloomOn = p.glare && s.bloom > 0.001f;
        gl.Disable(GL_BLEND);
        gl.Disable(GL_SCISSOR_TEST);
        gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);

        // Pass 1: palette + PAL composite + phosphor, once per emulated frame.
        int prevIdx;
        if (f.isNew || !havePhos_) {
            const int next = (phosCur_ + 1) % 3;
            upload(makeUniforms(s, p, 1.0f, !havePhos_));
            framePass(f, p, phos_[phosCur_], phos_[next]);
            prevIdx = phosCur_;
            phosCur_ = next;
            havePrev_ = havePhos_;   // there is a previous persisted frame only if phos was valid
            havePhos_ = true;
        } else {
            prevIdx = (phosCur_ + 2) % 3;   // the frame before the current one
        }
        const RenderTarget& cur = phos_[phosCur_];
        const RenderTarget& prev = havePrev_ ? phos_[prevIdx] : cur;
        blending_ = FrameBlend::shouldBlend(p.displayHz, contentHz_, blending_);
        const float alpha = havePrev_ && blending_ ? blendAlpha(f, p) : 1.0f;
        const auto u = makeUniforms(s, p, alpha, false);
        upload(u);

        // Pass 2: temporal blend of the two persisted frames.
        blend_.use();
        bindTex(0, prev.texture(), uBlendA_);
        bindTex(1, cur.texture(), uBlendB_);
        blendTex_.bind();
        tri_.draw();

        // Pass 3: bloom (half resolution, separable).
        GLuint bloomTex = black_.id();
        if (bloomOn) {
            const float step = s.bloomRadius;
            const float bw = float(W_ * hScale_ / 2), bh = float(H_ / 2);
            blur_.use();
            bindTex(0, blendTex_.texture(), uBlurSrc_);
            gl.Uniform4f(uBlurDir_, step / float(W_), 0, 1.0f / bw, 1.0f / bh);
            bloomA_.bind();
            tri_.draw();
            bindTex(0, bloomA_.texture(), uBlurSrc_);
            gl.Uniform4f(uBlurDir_, 0, step / float(H_), 1.0f / bw, 1.0f / bh);
            bloomB_.bind();
            tri_.draw();
            bloomTex = bloomB_.texture();
        }

        // Pass 4: beam, mask, curvature, bloom, vignette -> default framebuffer.
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        gl.Viewport(0, 0, p.fbW, p.fbH);
        const ShaderProgram& display = hScale_ == 1 ? display_ : wideDisplay_;
        display.use();
        bindTex(0, blendTex_.texture(), display.uniform("u_img"));
        bindTex(1, bloomTex, display.uniform("u_bloom"));
        gl.Uniform1f(display.uniform("u_fbH"), float(p.fbH));
        tri_.draw();
        gl.ActiveTexture(GL_TEXTURE0);
    }

    bool decodeFrame(const FrameInfo& f, const PresentParams& p, Decoded& out) override {
        RenderTarget target;
        out.width = W_ * hScale_; out.height = H_;
        if (!p.crt || !target.create(out.width, out.height, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST)) return false;
        gl.Disable(GL_BLEND);
        gl.Disable(GL_SCISSOR_TEST);
        gl.BindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);
        upload(makeUniforms(*p.crt, p, 1.0f, true));
        framePass(f, p, phos_[0], target);
        out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl.ReadPixels(0, 0, out.width, out.height, GL_RGBA, GL_FLOAT, out.rgba.data());
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
        return gl.GetError() == GL_NO_ERROR;
    }

private:
    // The per-emulated-frame pass: index texture (+ previous persisted frame) -> linear light. Machines
    // with their own signal model get their program and bindings here.
    void framePass(const FrameInfo& f, const PresentParams& p, const RenderTarget& previous, const RenderTarget& target) {
        const bool nes = f.format.kind == MachineKind::Nes;
        const ShaderProgram& prog = nes ? nesFrame_ : frame_;
        prog.use();
        if (nes) bindComposite(prog, f, *p.crt);
        bindTex(0, f.indexTex, prog.uniform("u_idx"));
        bindTex(1, previous.texture(), prog.uniform("u_prev"));
        bindTex(2, p.paletteTex, prog.uniform("u_pal"));
        target.bind();
        tri_.draw();
    }

    // Signal table and kernels of PASS_NES_FRAME.
    void bindComposite(const ShaderProgram& prog, const FrameInfo& f, const CRTSettings& s) {
        const int region = f.format.nesRegion;
        Texture2D& table = nesTables_[region];
        if (!table.id())
            table.create(nescomposite::kPixels, nescomposite::kTableRows, GL_R32F, GL_RED, GL_FLOAT, GL_NEAREST,
                         nescomposite::signalTable(region).data());
        const std::array<float, 3> key{float(region), s.lumaBandwidthMHz, s.chromaBandwidthMHz};
        if (nesKernels_.count == 0 || key != nesKey_) {
            nesKernels_ = nescomposite::kernels(region, s.lumaBandwidthMHz, s.chromaBandwidthMHz);
            nesKey_ = key;
        }
        const std::vector<float> params = nescomposite::parameters(nesKernels_, f.format, f.phase, s.dotCrawl);
        gl.BindBuffer(GL_UNIFORM_BUFFER, nesUbo_);
        gl.BufferSubData(GL_UNIFORM_BUFFER, 0, GLsizeiptr(params.size() * 4), params.data());
        gl.BindBufferBase(GL_UNIFORM_BUFFER, 1, nesUbo_);
        bindTex(3, table.id(), prog.uniform("u_table"));
    }

    void upload(const std::array<float, kUniformFloats>& u) {
        gl.BindBuffer(GL_UNIFORM_BUFFER, ubo_);
        gl.BufferSubData(GL_UNIFORM_BUFFER, 0, kUniformFloats * 4, u.data());
    }
    void bindTex(int unit, GLuint tex, GLint loc) {
        gl.ActiveTexture(GL_TEXTURE0 + unit);
        gl.BindTexture(GL_TEXTURE_2D, tex);
        gl.Uniform1i(loc, unit);
    }

    float blendAlpha(const FrameInfo& f, const PresentParams& p) const {
        if (!p.frameBlending || !havePrev_) return 1.0f;
        const double dt = f.timestamp - f.prevTimestamp;
        if (!(dt > 0.004 && dt < 0.06)) return 1.0f;
        const double v = p.now - dt - 0.002;   // present one frame behind so both frames exist
        return float(std::min(std::max((v - f.prevTimestamp) / dt, 0.0), 1.0));
    }

    std::array<float, kUniformFloats> makeUniforms(const CRTSettings& s, const PresentParams& p, float alpha, bool firstFrame) const {
        // Gaussian low-pass whose -3 dB point is `bw`: sigma_t = sqrt(ln2) / (2 pi bw); in pixels: x 7 MHz pixel clock.
        auto sigma = [](float bwMHz) {
            return float(std::sqrt(0.69314718056) / (2.0 * 3.14159265358979 * std::max(bwMHz, 0.05f)) * 7.0);
        };
        const bool g = p.glare;
        // Horizontal beam loop: 2 texels at the source resolution; with a wider processed image about
        // 3 sigma (widest beam), at most 6.
        const float widest = std::max(s.hSpot * (g ? 1.6f : 1.0f), 0.05f) * float(hScale_);
        const float hRadius = hScale_ == 1 ? 2.0f : std::min(std::max(std::ceil(2.5f * widest), 2.0f), 6.0f);
        return {
            s.palEnabled ? 1.0f : 0.0f, sigma(s.chromaBandwidthMHz), sigma(s.lumaBandwidthMHz), s.delayLine,
            firstFrame ? 0.0f : s.phosphorDecay, s.crtGamma, s.saturation, s.brightness,
            s.scanlines, s.beamMin, s.beamMax, s.hSpot,
            float(int(s.maskType)), s.maskStrength, s.maskScale, g ? s.bloom : 0.0f,
            s.curvature, s.corner, s.vignette, s.noise,
            s.jitter, s.hum, float(p.now - startTime_), alpha,
            p.rect.x, p.rect.y, p.rect.w, p.rect.h,
            s.bloomRadius, float(W_), float(H_), g ? 1.0f : 0.0f,
            float(hScale_), float(p.cropY), hRadius, float(p.paletteSize - 1),
        };
    }

    int W_ = 0, H_ = 0;       // source size: the index texture
    int hScale_ = 1;          // the processed images are this many times as wide
    double contentHz_ = 50;
    bool blending_ = true;
    double startTime_ = nowSeconds();
    ShaderProgram frame_, nesFrame_, blend_, blur_, display_, wideDisplay_;   // wide: for hScale > 1
    RenderTarget phos_[3];
    RenderTarget blendTex_, bloomA_, bloomB_;
    Texture2D black_;
    GLuint ubo_ = 0, nesUbo_ = 0;
    std::map<int, Texture2D> nesTables_;   // signal table per region
    nescomposite::Kernels nesKernels_;
    std::array<float, 3> nesKey_{};
    FullscreenTriangle tri_;
    int phosCur_ = 0;
    bool havePhos_ = false, havePrev_ = false;
    GLint uBlendA_ = -1, uBlendB_ = -1, uBlurSrc_ = -1, uBlurDir_ = -1;
};

}  // namespace

std::unique_ptr<IDisplayPipeline> makeCrtPipeline() { return std::make_unique<CrtPipeline>(); }

}  // namespace zx
