/// Always-available minimal shader: palette lookup + nearest sampling. Used for the
/// "Raw pixels" preset and as the fallback when the CRT library fails to compile.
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
    """
}
