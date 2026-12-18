#version 440

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_fg;
layout(location = 2) in vec4 v_bg;
layout(location = 3) in float v_mode;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

layout(binding = 1) uniform sampler2D glyphAtlas;

// DirectWrite-calibrated stem contrast enhancement per RGB subpixel channel.
// Bright foregrounds on dark surfaces receive stronger stem boost while dark
// foregrounds on light surfaces stay crisp without over-bolding.
vec3 enhanceClearType(vec3 cov, vec3 fgRgb) {
    float fgLuma = dot(fgRgb, vec3(0.299, 0.587, 0.114));
    float gammaExp = mix(0.92, 0.72, fgLuma);
    vec3 boosted = pow(max(cov, vec3(0.0001)), vec3(gammaExp));
    return mix(vec3(0.0), boosted, step(vec3(0.001), cov));
}

void main() {
    vec4 tex = texture(glyphAtlas, v_uv);

    if (v_mode > 1.5) {
        // Mode 2: Full-color premultiplied RGBA8888 glyph (e.g. color emoji).
        float modAlpha = v_fg.a * qt_Opacity;
        fragColor = tex * modAlpha;
        return;
    }

    if (v_mode > 0.5) {
        // Mode 1: ClearType 3x1 RGB LCD subpixel coverage.
        if (tex.a < 0.001) {
            fragColor = vec4(0.0);
            return;
        }
        vec3 cov = enhanceClearType(tex.rgb, v_fg.rgb);
        if (v_bg.a >= 0.98) {
            // Opaque cell background: portable per-subpixel RGB blend across D3D11/Vulkan/Metal/GL.
            vec3 blended = mix(v_bg.rgb, v_fg.rgb, cov * v_fg.a);
            fragColor = vec4(blended * qt_Opacity, qt_Opacity);
        } else {
            // Translucent glass backdrop: balanced luminance coverage without dark halo artifacts.
            float monoCov = dot(cov, vec3(0.299, 0.587, 0.114));
            float finalAlpha = monoCov * v_fg.a * qt_Opacity;
            fragColor = vec4(v_fg.rgb * finalAlpha, finalAlpha);
        }
        return;
    }

    // Mode 0: Grayscale alpha mask and procedural Powerline vector caps.
    float finalAlpha = tex.a * v_fg.a * qt_Opacity;
    fragColor = vec4(v_fg.rgb * finalAlpha, finalAlpha);
}
