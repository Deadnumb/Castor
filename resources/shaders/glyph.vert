#version 440

layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_color;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};

void main() {
    v_uv = a_uv;
    v_color = a_color;
    gl_Position = qt_Matrix * vec4(a_pos, 0.0, 1.0);
}
