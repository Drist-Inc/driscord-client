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

layout(binding = 1) uniform sampler2D texY;
layout(binding = 2) uniform sampler2D texUV;

#if defined(MATRIX_BT709)
const float KR = 0.2126;
const float KB = 0.0722;
#elif defined(MATRIX_BT601)
const float KR = 0.2990;
const float KB = 0.1140;
#elif defined(MATRIX_BT2020)
const float KR = 0.2627;
const float KB = 0.0593;
#else
#error "Define one of MATRIX_BT709, MATRIX_BT601, MATRIX_BT2020"
#endif

const float KG = 1.0 - KR - KB;

#if defined(BITS_10)
const float UV_OFFSET = 32768.0 / 65535.0;
#if defined(RANGE_FULL)
const float Y_OFFSET = 0.0;
const float Y_SCALE = 65535.0 / 65472.0;
const float UV_SCALE = 65535.0 / 65472.0;
#elif defined(RANGE_LIMITED)
const float Y_OFFSET = 4096.0 / 65535.0;
const float Y_SCALE = 65535.0 / 56064.0;
const float UV_SCALE = 65535.0 / 57344.0;
#else
#error "Define RANGE_LIMITED or RANGE_FULL"
#endif
#else
const float UV_OFFSET = 128.0 / 255.0;
#if defined(RANGE_FULL)
const float Y_OFFSET = 0.0;
const float Y_SCALE = 1.0;
const float UV_SCALE = 1.0;
#elif defined(RANGE_LIMITED)
const float Y_OFFSET = 16.0 / 255.0;
const float Y_SCALE = 255.0 / 219.0;
const float UV_SCALE = 255.0 / 224.0;
#else
#error "Define RANGE_LIMITED or RANGE_FULL"
#endif
#endif

const float VR_COEFF = (2.0 * (1.0 - KR)) * UV_SCALE;
const float UG_COEFF = (-2.0 * KB * (1.0 - KB) / KG) * UV_SCALE;
const float VG_COEFF = (-2.0 * KR * (1.0 - KR) / KG) * UV_SCALE;
const float UB_COEFF = (2.0 * (1.0 - KB)) * UV_SCALE;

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
    float yRaw = texture(texY, vTexCoord).r;
    vec2 uvRaw = texture(texUV, vTexCoord).rg;

    float y = (yRaw - Y_OFFSET) * Y_SCALE;
    float u = uvRaw.x - UV_OFFSET;
    float v = uvRaw.y - UV_OFFSET;

    vec3 rgb = clamp(vec3(
        y + VR_COEFF * v,
        y + UG_COEFF * u + VG_COEFF * v,
        y + UB_COEFF * u
    ), 0.0, 1.0);

    float alpha = videoAlpha();
    fragColor = vec4(rgb * alpha, alpha);
}
