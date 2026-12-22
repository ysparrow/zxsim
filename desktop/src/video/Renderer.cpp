#include "video/Renderer.h"

#include <algorithm>

#include "emu/NesSupport.h"
#include "platform/Log.h"
#include "platform/Paths.h"
#include "platform/Png.h"
#include "video/GLUtil.h"
#include "video/Palette.h"

namespace zx {

Renderer::Renderer(FrameMailbox& mailbox) : mailbox_(mailbox) {}
Renderer::~Renderer() { shutdown(); }

void Renderer::setPalette(PaletteKind k) {
    if (k != paletteKind_) paletteDirty_ = true;
    paletteKind_ = k;
}

bool Renderer::init() {
    shaderDir_ = paths::findShaderDir();
    log("GL %s | %s", (const char*)gl.GetString(GL_VERSION), (const char*)gl.GetString(GL_RENDERER));
    log("shaders: %s", shaderDir_.empty() ? "(embedded fallback)" : shaderDir_.c_str());
    raw_ = makeRawPipeline();
    PipelineInit pi;
    pi.shaderDir = shaderDir_;
    pi.format = format_;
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
    paths::Bytes b;
    std::string serr;
    if (shaderDir_.empty() || !paths::readFile(shaderDir_ + "/skin.glsl", b) ||
        !skinProg_.build(std::string(b.begin(), b.end()), "", serr))
        log("skin.glsl failed, skins are not drawn: %s", serr.c_str());
    tri_.init();
    setFormat(format_);
    selectPipeline();
    fpsStart_ = nowSeconds();
    return true;
}

// New index textures and no history: the machine (or its geometry) changed.
void Renderer::setFormat(const FrameFormat& f) {
    format_ = f;
    tsCur_ = tsPrev_ = 0;
    idxCursor_ = 0;
    paletteDirty_ = true;
    if (idxTex_[0]) gl.DeleteTextures(3, idxTex_);
    gl.GenTextures(3, idxTex_);
    const bool wide = f.bytesPerPixel == 2;
    for (GLuint t : idxTex_) {
        gl.BindTexture(GL_TEXTURE_2D, t);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
        gl.TexImage2D(GL_TEXTURE_2D, 0, wide ? GL_R16UI : GL_R8UI, f.width, f.height, 0, GL_RED_INTEGER,
                      wide ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE, nullptr);
    }
    if (crtPipe_ && !crtPipe_->setFormat(f)) {
        log("CRT pipeline: no textures for %dx%d, using the raw path", f.width, f.height);
        shaderStatus_ = "CRT textures failed";
        if (active_ == crtPipe_.get()) active_ = nullptr;
        crtPipe_->shutdown();
        crtPipe_.reset();
    }
}

void Renderer::upload(const void* data) {
    idxCursor_ = (idxCursor_ + 1) % 3;
    gl.BindTexture(GL_TEXTURE_2D, idxTex_[idxCursor_]);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, format_.width, format_.height, GL_RED_INTEGER,
                     format_.bytesPerPixel == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE, data);
}

void Renderer::updatePalette() {
    if (!paletteDirty_) return;
    paletteDirty_ = false;
    std::vector<float> rgba;
    if (format_.kind == MachineKind::Nes) {
        const std::vector<float>& rgb = nesPalette(format_.nesRegion);
        for (size_t i = 0; i + 2 < rgb.size(); i += 3) rgba.insert(rgba.end(), {rgb[i], rgb[i + 1], rgb[i + 2], 1.0f});
    } else {
        rgba.resize(64);
        paletteTable(paletteKind_, rgba.data());
    }
    paletteSize_ = int(rgba.size() / 4);
    paletteTex_.create(paletteSize_, 1, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, rgba.data());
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
    paletteTex_.reset(); skinTex_.reset(); skinProg_.reset();
    paletteDirty_ = true;
    skinId_.clear();
    tri_.shutdown();
}

void Renderer::setSkin(const std::string& id) {
    if (id == skinId_) return;
    skinId_ = id;
    skinTex_.reset();
    const Skin* s = findSkin(id);
    if (!s || !skinProg_) return;
    paths::Bytes file;
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    if (!paths::readFile(s->path, file) || !decodePngRgba(file, w, h, px)) {
        log("cannot load the skin %s", id.c_str());
        return;
    }
    // Premultiplied, so that filtering does not pull in the colour of transparent texels.
    for (size_t i = 0; i < px.size(); i += 4)
        for (size_t k = i; k < i + 3; ++k) px[k] = uint8_t((px[k] * px[i + 3] + 127) / 255);
    skinTex_.create(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, px.data());
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    skin_ = *s;
}

Skin::Layout Renderer::skinLayout(int w, int h, int y0) const {
    Skin::Layout l = skin_.layout({float(w), float(h)});
    l.frame.y += float(y0);
    l.glass.y += float(y0);
    return l;
}

// Over the finished picture. The default framebuffer holds sRGB values, so the anti-aliased edges are
// blended in those (the Mac app blends in linear light; only the edge pixels differ).
void Renderer::drawSkin(int fbW, int fbH, int topInset) {
    if (!skinTex_.id()) return;
    const Skin::Rect f = skinLayout(fbW, std::max(1, fbH - topInset), topInset).frame;
    gl.Viewport(0, 0, fbW, fbH);
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    skinProg_.use();
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, skinTex_.id());
    gl.Uniform1i(skinProg_.uniform("u_skin"), 0);
    gl.Uniform4f(skinProg_.uniform("u_frame"), f.x / float(fbW), f.y / float(fbH), f.w / float(fbW), f.h / float(fbH));
    tri_.drawStrip(4);
    gl.Disable(GL_BLEND);
}

int Renderer::cropY() const { return std::min(std::max(cropLines[size_t(format_.kind)], 0), format_.height / 4); }

Rect Renderer::displayRect(int w, int h, int y0) const {
    const float par = aspectCorrection ? format_.pixelAspect : 1.0f;
    const float aspect = float(format_.width) * par / float(format_.height - 2 * cropY());
    Skin::Rect area{0, float(y0), float(w), float(h)};
    if (skinTex_.id()) area = skinLayout(w, h, y0).glass;
    float rw = area.w, rh = area.h;
    if (area.w / area.h > aspect) rw = area.h * aspect; else rh = area.w / aspect;
    return {area.x + (area.w - rw) / 2, area.y + (area.h - rh) / 2, rw, rh};
}

PresentParams Renderer::params(double now) {
    updatePalette();
    PresentParams pp;
    pp.now = now;
    pp.paletteTex = paletteTex_.id();
    pp.paletteSize = paletteSize_;
    pp.cropY = cropY();
    pp.displayHz = displayHz;
    pp.frameBlending = frameBlending;
    pp.glare = glare;
    pp.crt = &crt;
    return pp;
}

void Renderer::draw(int fbW, int fbH, int topInset) {
    FrameMailbox::Frame f;
    const bool have = mailbox_.latest(f);
    bool isNew = false;
    if (have && f.seq != lastSeq_) {
        isNew = true;
        lastSeq_ = f.seq;
        if (f.format != format_) setFormat(f.format);
        phase_ = f.phase;
        upload(f.data);
        tsPrev_ = tsCur_;
        tsCur_ = f.timestamp;
    }

    // After setFormat(), which renders into textures of its own.
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.Viewport(0, 0, fbW, fbH);
    gl.Disable(GL_SCISSOR_TEST);
    gl.Disable(GL_BLEND);   // ImGui leaves it on
    gl.ClearColor(0, 0, 0, 1);
    gl.Clear(GL_COLOR_BUFFER_BIT);
    if (!have) return;
    selectPipeline();
    if (!active_) return;
    haveFrame_ = true;
    double now = nowSeconds();
    FrameInfo fi;
    fi.indexTex = idxTex_[idxCursor_];
    fi.seq = f.seq;
    fi.isNew = isNew;
    fi.timestamp = tsCur_;
    fi.prevTimestamp = tsPrev_;
    fi.format = format_;
    fi.phase = phase_;
    PresentParams pp = params(now);
    pp.fbW = fbW; pp.fbH = fbH;
    pp.rect = displayRect(fbW, std::max(1, fbH - topInset), topInset);
    active_->present(fi, pp);
    drawSkin(fbW, fbH, topInset);

    ++fpsCount_;
    if (now - fpsStart_ >= 1.0) { displayFPS_ = fpsCount_ / (now - fpsStart_); fpsCount_ = 0; fpsStart_ = now; }
}

bool Renderer::decodeFrame(const void* data, const FrameFormat& format, const FrameSignalPhase& phase, IDisplayPipeline::Decoded& out) {
    if (format != format_) setFormat(format);
    if (!crtPipe_) return false;
    phase_ = phase;
    upload(data);
    FrameInfo fi;
    fi.indexTex = idxTex_[idxCursor_];
    fi.format = format_;
    fi.phase = phase_;
    return crtPipe_->decodeFrame(fi, params(nowSeconds()), out);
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
uniform sampler2D u_pal;
uniform float u_cropY;
uniform uint u_mask;
out vec4 o_color;
void main() {
    vec2 frag = vec2(gl_FragCoord.x, u_fbH - gl_FragCoord.y);
    vec2 uv = (frag - u_rect.xy) / u_rect.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }
    ivec2 p = ivec2(uv * vec2(u_src.x, u_src.y - 2.0 * u_cropY) + vec2(0.0, u_cropY));
    int i = int(texelFetch(u_idx, p, 0).r & u_mask);
    o_color = vec4(texelFetch(u_pal, ivec2(i, 0), 0).rgb, 1.0);
}
#endif
)GLSL";

class RawPipeline : public IDisplayPipeline {
public:
    const char* name() const override { return "raw"; }

    bool init(const PipelineInit& in, std::string& error) override {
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
        uCrop_ = prog_.uniform("u_cropY"); uMask_ = prog_.uniform("u_mask");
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
        gl.Uniform2f(uSrc_, float(frame.format.width), float(frame.format.height));
        gl.Uniform1f(uCrop_, float(p.cropY));
        gl.Uniform1ui(uMask_, GLuint(p.paletteSize - 1));
        gl.Uniform1f(uFbH_, float(p.fbH));
        gl.ActiveTexture(GL_TEXTURE1);
        gl.BindTexture(GL_TEXTURE_2D, p.paletteTex);
        gl.Uniform1i(uPal_, 1);
        gl.ActiveTexture(GL_TEXTURE0);
        tri_.draw();
    }

private:
    ShaderProgram prog_;
    FullscreenTriangle tri_;
    GLint uIdx_ = -1, uRect_ = -1, uSrc_ = -1, uFbH_ = -1, uPal_ = -1, uCrop_ = -1, uMask_ = -1;
};

}  // namespace

std::unique_ptr<IDisplayPipeline> makeRawPipeline() { return std::make_unique<RawPipeline>(); }

}  // namespace zx
