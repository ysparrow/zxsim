/// Always-available minimal shader: palette lookup + nearest sampling. Used for the
/// "Raw pixels" preset and as the fallback when the CRT library fails to compile.
/// Also draws the skin over either picture.
enum RawShader {
    static let source = """
    #include <metal_stdlib>
    using namespace metal;
    struct VOut { float4 pos [[position]]; };
    vertex VOut raw_vs(uint vid [[vertex_id]]) {
        float2 p = float2(float((vid << 1) & 2u), float(vid & 2u));
        VOut o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); return o;
    }
    inline float3 srgb2lin(float3 c) {
        return select(pow((c + 0.055) / 1.055, float3(2.4)), c / 12.92, c <= 0.04045);
    }
    // ru: rectX, rectY, rectW, rectH, srcW, srcH, cropY, indexMask
    fragment float4 raw_fs(VOut in [[stage_in]],
                           texture2d<uint, access::read> idx [[texture(0)]],
                           constant float* ru [[buffer(0)]],
                           constant float4* pal [[buffer(1)]]) {
        float2 uv = (in.pos.xy - float2(ru[0], ru[1])) / float2(ru[2], ru[3]);
        if (any(uv < 0.0) || any(uv >= 1.0)) return float4(0, 0, 0, 1);
        uint2 p = uint2(uv * float2(ru[4], ru[5] - 2.0 * ru[6]) + float2(0.0, ru[6]));
        return float4(srgb2lin(pal[idx.read(p).r & uint(ru[7])].rgb), 1.0);
    }

    // The skin: a premultiplied image over the finished picture.
    // r: x, y, width, height of the frame as fractions of the drawable.
    struct SkinOut { float4 pos [[position]]; float2 uv; };
    vertex SkinOut skin_vs(uint vid [[vertex_id]], constant float4& r [[buffer(0)]]) {
        float2 uv = float2(float(vid & 1u), float(vid >> 1));
        float2 p = r.xy + uv * r.zw;
        SkinOut o; o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0); o.uv = uv; return o;
    }
    fragment float4 skin_fs(SkinOut in [[stage_in]], texture2d<float> skin [[texture(0)]]) {
        constexpr sampler s(filter::linear, mip_filter::linear, address::clamp_to_edge);
        return skin.sample(s, in.uv);
    }
    """
}
