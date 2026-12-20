#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    vec4 uTrackColor;
    vec4 uArcColor;
    float uRotation;
    float uDashPhase;
    float uThickness;
};

const float TAU = 6.28318530718;

float easeInOutCubic(float t) {
    return t < 0.5 ? 4.0 * t * t * t : 1.0 - pow(-2.0 * t + 2.0, 3.0) * 0.5;
}

vec2 dirFromTurn(float turn) {
    float a = turn * TAU;
    return vec2(sin(a), -cos(a));
}

void main() {
    vec2 p = qt_TexCoord0 * 2.0 - 1.0;
    float r = length(p);
    float ringR = 0.78;
    float halfW = max(0.04, uThickness);
    float aa = max(fwidth(r), 0.025);

    // Complete subtle circular track
    float trackDist = abs(r - ringR);
    float trackCov = 1.0 - smoothstep(halfW - aa, halfW + aa, trackDist);

    // Continuous dual-layer ring-resize motion:
    // phase [0, 0.5]: arc expands swiftly; phase [0.5, 1.0]: tail catches up seamlessly.
    float phase = fract(uDashPhase);
    float tailTurn;
    float headTurn;
    if (phase < 0.5) {
        float t = easeInOutCubic(phase * 2.0);
        tailTurn = mix(0.0, 0.268, t);
        headTurn = mix(0.045, 0.955, t);
    } else {
        float t = easeInOutCubic((phase - 0.5) * 2.0);
        tailTurn = mix(0.268, 1.0, t);
        headTurn = mix(0.955, 1.045, t);
    }

    float startTurn = fract(uRotation + tailTurn);
    float arcSpan = max(0.04, headTurn - tailTurn);
    float endTurn = fract(startTurn + arcSpan);

    // Clockwise turn from 12 o'clock (0, -1)
    float pixelTurn = fract(atan(p.x, -p.y) / TAU);
    float relTurn = fract(pixelTurn - startTurn);

    float arcDist;
    if (relTurn <= arcSpan) {
        arcDist = trackDist;
    } else {
        vec2 c0 = dirFromTurn(startTurn) * ringR;
        vec2 c1 = dirFromTurn(endTurn) * ringR;
        arcDist = min(length(p - c0), length(p - c1));
    }
    float arcCov = 1.0 - smoothstep(halfW - aa, halfW + aa, arcDist);

    // Premultiplied alpha source-over composite (arc over track)
    float tA = uTrackColor.a * trackCov;
    vec3 tRgb = uTrackColor.rgb * tA;
    float aA = uArcColor.a * arcCov;
    vec3 aRgb = uArcColor.rgb * aA;

    vec3 outRgb = aRgb + tRgb * (1.0 - aA);
    float outA = aA + tA * (1.0 - aA);
    fragColor = vec4(outRgb, outA) * qt_Opacity;
}
