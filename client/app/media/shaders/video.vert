#version 440

layout(location = 0) in vec4 qt_VertexPosition;
layout(location = 1) in vec2 qt_VertexTexCoord;

layout(location = 0) out vec2 vTexCoord;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    vec4 texRect;
    float qt_Opacity;
} ubuf;

out gl_PerVertex {
    vec4 gl_Position;
};

void main() {
    vTexCoord = ubuf.texRect.xy + qt_VertexTexCoord * ubuf.texRect.zw;
    gl_Position = ubuf.qt_Matrix * qt_VertexPosition;
}
