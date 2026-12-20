#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 uTrackBg;
    vec4 uTrackBorder;
    vec4 uGrad0;
    vec4 uGrad1;
    vec4 uGrad2;
    vec4 uGrad3;
    float uProgress;
    float uStopCount;
    float uWidthPx;
    float uHeightPx;
    float uThumbWidthPx;
};

float sdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float denom = max(dot(ba, ba), 1e-5);
    float h = clamp(dot(pa, ba) / denom, 0.0, 1.0);
    return length(pa - ba * h);
}

vec3 sampleSpectrum(float t) {
    float x = clamp(t, 0.0, 1.0);
    if (x < 0.35) {
        return mix(uGrad0.rgb, uGrad1.rgb, x / 0.35);
    }
    if (x < 0.70) {
        return mix(uGrad1.rgb, uGrad2.rgb, (x - 0.35) / 0.35);
    }
    return mix(uGrad2.rgb, uGrad3.rgb, (x - 0.70) / 0.30);
}

void main() {
    float w = max(12.0, uWidthPx);
    float h = max(12.0, uHeightPx);
    vec2 px = qt_TexCoord0 * vec2(w, h);

    float halfH = h * 0.5;
    float rad = max(2.0, halfH - 0.6);
    vec2 capL = vec2(halfH, halfH);
    vec2 capR = vec2(max(halfH, w - halfH), halfH);

    // Plump recessed iPhone-style rounded groove with subtle inner depth
    float dTrack = sdSegment(px, capL, capR) - rad;
    float trackCov = 1.0 - smoothstep(-0.75, 0.75, dTrack);
    float borderCov = smoothstep(-1.4, -0.35, dTrack) * trackCov;

    float topInnerShadow = smoothstep(0.32, 0.0, qt_TexCoord0.y) * 0.06;
    vec3 grooveRgb = max(vec3(0.0), uTrackBg.rgb - vec3(topInnerShadow));
    vec4 basePremul = vec4(grooveRgb * uTrackBg.a, uTrackBg.a) * trackCov;
    vec4 rimPremul = vec4(uTrackBorder.rgb * uTrackBorder.a, uTrackBorder.a) * borderCov;
    vec3 outRgb = rimPremul.rgb + basePremul.rgb * (1.0 - rimPremul.a);
    float outA = rimPremul.a + basePremul.a * (1.0 - rimPremul.a);

    // Full-bodied plump gradient fill spanning cleanly from left cap to the right edge of the wide thumb
    float inset = 2.0;
    float fillRad = max(2.0, halfH - inset);
    float thumbHalfW = max(fillRad, uThumbWidthPx * 0.5);
    float minCenter = inset + thumbHalfW;
    float maxCenter = max(minCenter, w - inset - thumbHalfW);
    float thumbCenterX = mix(minCenter, maxCenter, clamp(uProgress, 0.0, 1.0));
    float fillEndX = min(w - inset - fillRad, thumbCenterX + thumbHalfW - fillRad);
    float fillStartX = inset + fillRad;
    float dFill = sdSegment(px, vec2(fillStartX, halfH), vec2(max(fillStartX, fillEndX), halfH)) - fillRad;
    float fillCov = (1.0 - smoothstep(-0.75, 0.75, dFill)) * trackCov;

    float gradT = clamp((px.x - fillStartX) / max(1.0, (w - inset - fillRad) - fillStartX), 0.0, 1.0);
    vec3 gradCol = sampleSpectrum(gradT);

    // Pillowy liquid-glass top specular highlight & subtle lower bevel
    float topSheen = smoothstep(0.50, 0.06, qt_TexCoord0.y) * 0.28;
    float bottomRim = smoothstep(0.72, 1.0, qt_TexCoord0.y) * 0.12;
    gradCol = mix(gradCol, vec3(1.0), topSheen) * (1.0 - bottomRim);

    outRgb = gradCol * fillCov + outRgb * (1.0 - fillCov);
    outA = fillCov + outA * (1.0 - fillCov);

    // Clean tactile step dots nestled inside the plump track
    float stops = clamp(uStopCount, 2.0, 8.0);
    float dotCovMax = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (float(i) >= stops) {
            break;
        }
        float frac = float(i) / max(1.0, stops - 1.0);
        float sx = mix(minCenter, maxCenter, frac);
        float distDot = length(px - vec2(sx, halfH));
        float cov = 1.0 - smoothstep(1.3, 2.1, distDot);
        dotCovMax = max(dotCovMax, cov);
    }
    if (dotCovMax > 0.001) {
        float onFill = smoothstep(0.3, 0.7, fillCov);
        vec3 dotCol = mix(uTrackBorder.rgb, vec3(1.0), onFill);
        float dotA = dotCovMax * mix(0.50, 0.42, onFill) * trackCov;
        outRgb = dotCol * dotA + outRgb * (1.0 - dotA);
        outA = dotA + outA * (1.0 - dotA);
    }

    fragColor = vec4(outRgb, outA) * qt_Opacity;
}
