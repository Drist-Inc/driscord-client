#version 440

layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform VideoUniformBlock {
    mat4 qt_Matrix;
    vec4 texRect;
    float qt_Opacity;
    float cornerRadius;
    vec2 itemSize;
    float premultiplied;
    vec4 texToItem;
} video;

layout(binding = 1) uniform sampler2D tex0;

float videoAlpha() {
    float alpha = video.qt_Opacity;
    if (video.cornerRadius > 0.0) {
        vec2 pos = vTexCoord * video.texToItem.xy + video.texToItem.zw;
        vec2 halfSize = video.itemSize * 0.5;
        vec2 q = abs(pos - halfSize) - halfSize + video.cornerRadius;
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - video.cornerRadius;
        alpha *= clamp(0.5 - d / max(fwidth(d), 0.0001), 0.0, 1.0);
    }
    return alpha;
}

void main() {
    vec4 sampleColor = texture(tex0, vTexCoord);
#if defined(SWIZZLE_BGRA)
    vec3 rgb = sampleColor.bgr;
#else
    vec3 rgb = sampleColor.rgb;
#endif
#if defined(OPAQUE_ALPHA)
    fragColor = vec4(rgb, 1.0) * videoAlpha();
#else
    rgb *= mix(sampleColor.a, 1.0, video.premultiplied);
    fragColor = vec4(rgb, sampleColor.a) * videoAlpha();
#endif
}
