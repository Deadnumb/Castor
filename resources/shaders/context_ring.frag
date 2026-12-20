#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 uTrackColor;
    vec4 uFillColor;
    float uProgress;
    float uThickness;
};

const float TAU = 6.28318530718;

vec2 dirFromTurn(float turn) {
    float a = turn * TAU;
    return vec2(sin(a), -cos(a));
}

void main() {
    vec2 p = qt_TexCoord0 * 2.0 - 1.0;
    float r = length(p);
    float ringR = 0.76;
    float halfW = max(0.05, uThickness);
    float aa = max(fwidth(r), 0.025);

    // Complete subtle circular track
    float trackDist = abs(r - ringR);
    float trackCov = 1.0 - smoothstep(halfW - aa, halfW + aa, trackDist);

    // Clockwise progress arc starting at 12 o'clock (0, -1) with rounded caps
    float progress = clamp(uProgress, 0.0, 1.0);
    float arcCov = 0.0;
    if (progress > 0.001) {
        if (progress >= 0.999) {
            arcCov = trackCov;
        } else {
            float pixelTurn = fract(atan(p.x, -p.y) / TAU);
            float arcDist;
            if (pixelTurn <= progress) {
                arcDist = trackDist;
            } else {
                vec2 c0 = vec2(0.0, -ringR);
                vec2 c1 = dirFromTurn(progress) * ringR;
                arcDist = min(length(p - c0), length(p - c1));
            }
            arcCov = 1.0 - smoothstep(halfW - aa, halfW + aa, arcDist);
        }
    }

    // Premultiplied alpha source-over composite (fill arc over track)
    float tA = uTrackColor.a * trackCov;
    vec3 tRgb = uTrackColor.rgb * tA;
    float fA = uFillColor.a * arcCov;
    vec3 fRgb = uFillColor.rgb * fA;

    vec3 outRgb = fRgb + tRgb * (1.0 - fA);
    float outA = fA + tA * (1.0 - fA);
    fragColor = vec4(outRgb, outA) * qt_Opacity;
}
