#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    vec4 texRect;
    float qt_Opacity;
} ubuf;

layout(binding = 1) uniform sampler2D fgTex;
layout(binding = 2) uniform sampler2D coeffsATex;
layout(binding = 3) uniform sampler2D coeffsBTex;
layout(binding = 4) uniform sampler2D bgTex;

void main() {
    vec3 fgRgb = texture(fgTex, vTexCoord).rgb;
    float luma = dot(fgRgb, vec3(0.299, 0.587, 0.114));
    float a = texture(coeffsATex, vTexCoord).r;
    float b = texture(coeffsBTex, vTexCoord).r;
    float alpha = clamp(a * luma + b, 0.0, 1.0);
    vec3 bgRgb = texture(bgTex, vTexCoord).rgb;
    vec3 composed = mix(bgRgb, fgRgb, alpha);
    fragColor = vec4(composed * ubuf.qt_Opacity, ubuf.qt_Opacity);
}
