#version 440

layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_fg;
layout(location = 3) in vec4 a_bg;
layout(location = 4) in float a_mode;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_fg;
layout(location = 2) out vec4 v_bg;
layout(location = 3) out float v_mode;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

void main() {
    v_uv = a_uv;
    v_fg = a_fg;
    v_bg = a_bg;
    v_mode = a_mode;
    gl_Position = qt_Matrix * vec4(a_pos, 0.0, 1.0);
}
