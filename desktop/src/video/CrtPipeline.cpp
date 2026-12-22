// CRT display pipeline (port of the CRT path in Video/Renderer.swift; shaders in shaders/crt.glsl).
// frame pass (per emulated frame) -> blend -> bloom blur -> display pass (per refresh).
#include <algorithm>
#include <array>
#include <cmath>

#include "platform/Log.h"
#include "platform/Paths.h"
#include "video/GLUtil.h"
#include "video/Renderer.h"

namespace zx {

namespace {

constexpr int kUniformFloats = 32;

class CrtPipeline : public IDisplayPipeline {
public:
    ~CrtPipeline() override { shutdown(); }
    const char* name() const override { return "crt"; }

    bool init(const PipelineInit& in, std::string& error) override {
        W_ = in.srcW; H_ = in.srcH;
        paths::Bytes b;
        if (in.shaderDir.empty() || !paths::readFile(in.shaderDir + "/crt.glsl", b)) {
            error = "crt.glsl not found";
            return false;
        }
        const std::string src(b.begin(), b.end());
        struct P { ShaderProgram* prog; const char* define; };
        for (P p : {P{&frame_, "PASS_FRAME"}, P{&blend_, "PASS_BLEND"}, P{&blur_, "PASS_BLUR"}, P{&display_, "PASS_DISPLAY"}}) {
            std::string err;
            if (!p.prog->build(src, std::string("#define ") + p.define + " 1", err)) {
                error = std::string(p.define) + ":\n" + err;
                return false;
            }
        }
        for (ShaderProgram* p : {&frame_, &blend_, &blur_, &display_}) {
            GLuint idx = gl.GetUniformBlockIndex(p->id(), "Uniforms");
            if (idx != GL_INVALID_INDEX) gl.UniformBlockBinding(p->id(), idx, 0);   // unused block (blur) is fine
        }
        uFrameIdx_ = frame_.uniform("u_idx"); uFramePrev_ = frame_.uniform("u_prev"); uFramePal_ = frame_.uniform("u_pal");
        uBlendA_ = blend_.uniform("u_a"); uBlendB_ = blend_.uniform("u_b");
        uBlurSrc_ = blur_.uniform("u_src"); uBlurDir_ = blur_.uniform("u_dir");
        uDispImg_ = display_.uniform("u_img"); uDispBloom_ = display_.uniform("u_bloom"); uDispFbH_ = display_.uniform("u_fbH");

        bool ok = true;
        for (auto& t : phos_) ok &= t.create(W_, H_, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST);
        ok &= blendTex_.create(W_, H_, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);   // sampled bilinearly by the blur
        ok &= bloomA_.create(W_ / 2, H_ / 2, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
        ok &= bloomB_.create(W_ / 2, H_ / 2, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR);
        if (!ok) { error = "RGBA16F render targets are not supported"; return false; }
        const float zero[4] = {0, 0, 0, 0};
        black_.create(1, 1, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, zero);
        // Offscreen targets start undefined: clear them once so no NaN can leak in.
        gl.ClearColor(0, 0, 0, 1);
        for (RenderTarget* t : {&phos_[0], &phos_[1], &phos_[2], &blendTex_, &bloomA_, &bloomB_}) {
            t->bind();
            gl.Clear(GL_COLOR_BUFFER_BIT);
        }
        gl.BindFramebuffer(GL_FRAMEBUFFER, 0);

        gl.GenBuffers(1, &ubo_);
        gl.BindBuffer(GL_UNIFORM_BUFFER, ubo_);
        gl.BufferData(GL_UNIFORM_BUFFER, kUniformFloats * 4, nullptr, GL_DYNAMIC_DRAW);
        tri_.init();
        if (gl.GetError() != GL_NO_ERROR) { error = "GL error during CRT init"; return false; }
        return true;
    }

    void shutdown() override {
        frame_.reset(); blend_.reset(); blur_.reset(); display_.reset();
        for (auto& t : phos_) t.reset();
        blendTex_.reset(); bloomA_.reset(); bloomB_.reset(); black_.reset();
        if (ubo_) gl.DeleteBuffers(1, &ubo_);
        ubo_ = 0;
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
            frame_.use();
            bindTex(0, f.indexTex, uFrameIdx_);
            bindTex(1, phos_[phosCur_].texture(), uFramePrev_);
            gl.Uniform4fv(uFramePal_, 16, p.palette);
            phos_[next].bind();
            tri_.draw();
            prevIdx = phosCur_;
            phosCur_ = next;
            havePrev_ = havePhos_;   // there is a previous persisted frame only if phos was valid
            havePhos_ = true;
        } else {
            prevIdx = (phosCur_ + 2) % 3;   // the frame before the current one
        }
        const RenderTarget& cur = phos_[phosCur_];
        const RenderTarget& prev = havePrev_ ? phos_[prevIdx] : cur;
        const float alpha = havePrev_ ? blendAlpha(f, p) : 1.0f;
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
            const float bw = float(W_ / 2), bh = float(H_ / 2);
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
        display_.use();
        bindTex(0, blendTex_.texture(), uDispImg_);
        bindTex(1, bloomTex, uDispBloom_);
        gl.Uniform1f(uDispFbH_, float(p.fbH));
        tri_.draw();
        gl.ActiveTexture(GL_TEXTURE0);
    }

private:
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
        return {
            s.palEnabled ? 1.0f : 0.0f, sigma(s.chromaBandwidthMHz), sigma(s.lumaBandwidthMHz), s.delayLine,
            firstFrame ? 0.0f : s.phosphorDecay, s.crtGamma, s.saturation, s.brightness,
            s.scanlines, s.beamMin, s.beamMax, s.hSpot,
            float(int(s.maskType)), s.maskStrength, s.maskScale, g ? s.bloom : 0.0f,
            s.curvature, s.corner, s.vignette, s.noise,
            s.jitter, s.hum, float(p.now - startTime_), alpha,
            p.rect.x, p.rect.y, p.rect.w, p.rect.h,
            s.bloomRadius, float(W_), float(H_), g ? 1.0f : 0.0f,
        };
    }

    int W_ = 0, H_ = 0;
    double startTime_ = nowSeconds();
    ShaderProgram frame_, blend_, blur_, display_;
    RenderTarget phos_[3];
    RenderTarget blendTex_, bloomA_, bloomB_;
    Texture2D black_;
    GLuint ubo_ = 0;
    FullscreenTriangle tri_;
    int phosCur_ = 0;
    bool havePhos_ = false, havePrev_ = false;
    GLint uFrameIdx_ = -1, uFramePrev_ = -1, uFramePal_ = -1, uBlendA_ = -1, uBlendB_ = -1, uBlurSrc_ = -1,
          uBlurDir_ = -1, uDispImg_ = -1, uDispBloom_ = -1, uDispFbH_ = -1;
};

}  // namespace

std::unique_ptr<IDisplayPipeline> makeCrtPipeline() { return std::make_unique<CrtPipeline>(); }

}  // namespace zx
