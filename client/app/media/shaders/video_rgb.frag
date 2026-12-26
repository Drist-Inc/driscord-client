#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    vec4 texRect;
    float qt_Opacity;
} ubuf;

layout(binding = 1) uniform sampler2D tex0;

void main() {
    vec4 sampleColor = texture(tex0, vTexCoord);
#if defined(SWIZZLE_BGRA)
    vec3 rgb = sampleColor.bgr;
#else
    vec3 rgb = sampleColor.rgb;
#endif
#if defined(OPAQUE_ALPHA)
    fragColor = vec4(rgb * ubuf.qt_Opacity, ubuf.qt_Opacity);
#else
    float a = sampleColor.a * ubuf.qt_Opacity;
    fragColor = vec4(rgb * a, a);
#endif
}
