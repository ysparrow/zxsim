#include "video/Renderer.h"

#include <algorithm>

#include "platform/Log.h"
#include "platform/Paths.h"
#include "video/GLUtil.h"
#include "video/Palette.h"

namespace zx {

Renderer::Renderer(FrameMailbox& mailbox) : mailbox_(mailbox) { paletteTable(paletteKind_, palette_); }
Renderer::~Renderer() { shutdown(); }

void Renderer::setPalette(PaletteKind k) {
    paletteKind_ = k;
    paletteTable(k, palette_);
}

bool Renderer::init() {
    shaderDir_ = paths::findShaderDir();
    log("GL %s | %s", (const char*)gl.GetString(GL_VERSION), (const char*)gl.GetString(GL_RENDERER));
    log("shaders: %s", shaderDir_.empty() ? "(embedded fallback)" : shaderDir_.c_str());
    gl.GenTextures(3, idxTex_);
    for (GLuint t : idxTex_) {
        gl.BindTexture(GL_TEXTURE_2D, t);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, FrameMailbox::kWidth, FrameMailbox::kHeight, 0,
                      GL_RED_INTEGER, GL_UNSIGNED_BYTE, nullptr);
    }
    raw_ = makeRawPipeline();
    PipelineInit pi;
    pi.shaderDir = shaderDir_;
    pi.srcW = FrameMailbox::kWidth;
    pi.srcH = FrameMailbox::kHeight;
    std::string err;
    if (!raw_->init(pi, err)) {
        log("raw pipeline failed: %s", err.c_str());
        shaderStatus_ = "raw shader failed";
        return false;
    }
    shaderStatus_ = "raw shader OK";
    crtPipe_ = makeCrtPipeline();
    std::string cerr;
    if (crtPipe_->init(pi, cerr)) {
        shaderStatus_ = "CRT shader OK";
    } else {
        log("CRT pipeline failed, using the raw path: %s", cerr.c_str());
        shaderStatus_ = "CRT shader failed";
        crtPipe_->shutdown();
        crtPipe_.reset();
    }
    selectPipeline();
    fpsStart_ = nowSeconds();
    return true;
}

void Renderer::selectPipeline() {
    IDisplayPipeline* want = (crtPipe_ && crt.preset != Preset::Raw) ? crtPipe_.get() : raw_.get();
    if (want == active_) return;
    if (active_) active_->deactivate();   // drop phosphor history when leaving the CRT path
    active_ = want;
}

void Renderer::shutdown() {
    if (crtPipe_) { crtPipe_->shutdown(); crtPipe_.reset(); }
    if (raw_) { raw_->shutdown(); raw_.reset(); }
    active_ = nullptr;
    if (idxTex_[0]) gl.DeleteTextures(3, idxTex_);
    idxTex_[0] = idxTex_[1] = idxTex_[2] = 0;
}

Rect Renderer::displayRect(int w, int h, int y0) const {
    const float par = aspectCorrection ? 1.0546f : 1.0f;
    const float aspect = float(FrameMailbox::kWidth) * par / float(FrameMailbox::kHeight);
    float dw = float(w), dh = float(h), rw = dw, rh = dh;
    if (dw / dh > aspect) rw = dh * aspect; else rh = dw / aspect;
    return {(dw - rw) / 2, float(y0) + (dh - rh) / 2, rw, rh};
}

void Renderer::draw(int fbW, int fbH, int topInset) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.Viewport(0, 0, fbW, fbH);
    gl.Disable(GL_SCISSOR_TEST);
    gl.ClearColor(0, 0, 0, 1);
    gl.Clear(GL_COLOR_BUFFER_BIT);

    selectPipeline();
    FrameMailbox::Frame f;
    if (!active_ || !mailbox_.latest(f)) return;
    haveFrame_ = true;
    bool isNew = false;
    if (f.seq != lastSeq_) {
        isNew = true;
        lastSeq_ = f.seq;
        idxCursor_ = (idxCursor_ + 1) % 3;
        gl.BindTexture(GL_TEXTURE_2D, idxTex_[idxCursor_]);
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FrameMailbox::kWidth, FrameMailbox::kHeight,
                         GL_RED_INTEGER, GL_UNSIGNED_BYTE, f.data);
        tsPrev_ = tsCur_;
        tsCur_ = f.timestamp;
    }
    double now = nowSeconds();
    FrameInfo fi;
    fi.indexTex = idxTex_[idxCursor_];
    fi.seq = f.seq;
    fi.isNew = isNew;
    fi.timestamp = tsCur_;
    fi.prevTimestamp = tsPrev_;
    PresentParams pp;
    pp.fbW = fbW; pp.fbH = fbH;
    pp.rect = displayRect(fbW, std::max(1, fbH - topInset), topInset);
    pp.now = now;
    pp.palette = palette_;
    pp.frameBlending = frameBlending;
    pp.glare = glare;
    pp.crt = &crt;
    active_->present(fi, pp);

    ++fpsCount_;
    if (now - fpsStart_ >= 1.0) { displayFPS_ = fpsCount_ / (now - fpsStart_); fpsCount_ = 0; fpsStart_ = now; }
}

bool Renderer::readPixels(int w, int h, std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> raw(size_t(w) * h * 4);
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.ReadBuffer(GL_BACK);
    gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
    gl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
    rgba.resize(raw.size());
    for (int y = 0; y < h; ++y)   // GL is bottom-up
        std::copy_n(&raw[size_t(h - 1 - y) * w * 4], size_t(w) * 4, &rgba[size_t(y) * w * 4]);
    return gl.GetError() == GL_NO_ERROR;
}

// ---------------------------------------------------------------------------------------------
// RawPipeline

namespace {

const char* kEmbeddedRaw = R"GLSL(
#ifdef VERTEX_SHADER
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
#endif
#ifdef FRAGMENT_SHADER
uniform usampler2D u_idx;
uniform vec4 u_rect;
uniform vec2 u_src;
uniform float u_fbH;
uniform vec4 u_pal[16];
out vec4 o_color;
void main() {
    vec2 frag = vec2(gl_FragCoord.x, u_fbH - gl_FragCoord.y);
    vec2 uv = (frag - u_rect.xy) / u_rect.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }
    ivec2 p = ivec2(uv * u_src);
    o_color = vec4(u_pal[texelFetch(u_idx, p, 0).r & 15u].rgb, 1.0);
}
#endif
)GLSL";

class RawPipeline : public IDisplayPipeline {
public:
    const char* name() const override { return "raw"; }

    bool init(const PipelineInit& in, std::string& error) override {
        srcW_ = float(in.srcW); srcH_ = float(in.srcH);
        std::string src;
        paths::Bytes b;
        if (!in.shaderDir.empty() && paths::readFile(in.shaderDir + "/raw.glsl", b)) src.assign(b.begin(), b.end());
        std::string err;
        if (src.empty() || !prog_.build(src, "", err)) {
            if (!src.empty()) log("raw.glsl failed, using the embedded shader:\n%s", err.c_str());
            err.clear();
            if (!prog_.build(kEmbeddedRaw, "", err)) { error = err; return false; }
        }
        uIdx_ = prog_.uniform("u_idx"); uRect_ = prog_.uniform("u_rect"); uSrc_ = prog_.uniform("u_src");
        uFbH_ = prog_.uniform("u_fbH"); uPal_ = prog_.uniform("u_pal");
        tri_.init();
        return true;
    }

    void shutdown() override { prog_.reset(); tri_.shutdown(); }

    void present(const FrameInfo& frame, const PresentParams& p) override {
        prog_.use();
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D, frame.indexTex);
        gl.Uniform1i(uIdx_, 0);
        gl.Uniform4f(uRect_, p.rect.x, p.rect.y, p.rect.w, p.rect.h);
        gl.Uniform2f(uSrc_, srcW_, srcH_);
        gl.Uniform1f(uFbH_, float(p.fbH));
        gl.Uniform4fv(uPal_, 16, p.palette);
        tri_.draw();
    }

private:
    ShaderProgram prog_;
    FullscreenTriangle tri_;
    GLint uIdx_ = -1, uRect_ = -1, uSrc_ = -1, uFbH_ = -1, uPal_ = -1;
    float srcW_ = 0, srcH_ = 0;
};

}  // namespace

std::unique_ptr<IDisplayPipeline> makeRawPipeline() { return std::make_unique<RawPipeline>(); }

}  // namespace zx
