#version 440

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

layout(binding = 1) uniform sampler2D glyphAtlas;

void main() {
    float rawAlpha = texture(glyphAtlas, v_uv).a;
    // DirectWrite-style dark-background stem contrast enhancement for crisp readable monospace glyphs
    float alpha = rawAlpha > 0.001 ? pow(rawAlpha, 0.78) : 0.0;
    float finalAlpha = alpha * v_color.a * qt_Opacity;
    fragColor = vec4(v_color.rgb * finalAlpha, finalAlpha);
}
