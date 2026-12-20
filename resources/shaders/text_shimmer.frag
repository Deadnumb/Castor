#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 uHighlightColor;
    float uProgress;
};

layout(binding = 1) uniform sampler2D source;

void main() {
    vec4 tex = texture(source, qt_TexCoord0);
    if (tex.a < 0.001) {
        fragColor = vec4(0.0);
        return;
    }

    float sweepCenter = mix(-0.35, 1.35, fract(uProgress));
    float diag = qt_TexCoord0.x - qt_TexCoord0.y * 0.22;
    float d = (diag - sweepCenter) / 0.18;
    float band = exp(-d * d);

    float strength = clamp(band * uHighlightColor.a, 0.0, 1.0);
    vec3 outRgb = mix(tex.rgb, uHighlightColor.rgb * tex.a, strength);
    fragColor = vec4(outRgb, tex.a) * qt_Opacity;
}
