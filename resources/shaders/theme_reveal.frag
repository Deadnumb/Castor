#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec2 uOrigin;
    vec2 uResolution;
    float uProgress;
    float uMaxRadius;
};

layout(binding = 1) uniform sampler2D uPrevSnapshot;

void main() {
    vec2 deltaPx = (qt_TexCoord0 - uOrigin) * uResolution;
    float distPx = length(deltaPx);
    float radiusPx = uProgress * uMaxRadius;
    float feather = 16.0;

    // 0.0 inside the expanding circle (reveals new theme underneath),
    // 1.0 outside (preserves snapshot of previous theme).
    float prevMask = smoothstep(radiusPx - feather, radiusPx + feather, distPx);
    vec4 prev = texture(uPrevSnapshot, qt_TexCoord0);
    fragColor = prev * prevMask * qt_Opacity;
}
