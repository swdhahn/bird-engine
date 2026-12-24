#version 450

layout(location = 0) in vec2 fragTexCoord;

layout(binding = 0) uniform sampler2D screenTexture;

layout(location = 0) out vec4 FragColor;

// FXAA Settings
// FXAA_SPAN_MAX: The maximum distance to search for an edge end.
// FXAA_REDUCE_MIN: Bias to avoid division by zero.
// FXAA_REDUCE_MUL: Controls how much the algorithm reduces AA on low contrast areas.
#define FXAA_SPAN_MAX 8.0
#define FXAA_REDUCE_MUL   (1.0/8.0)
#define FXAA_REDUCE_MIN   (1.0/128.0)

// The antialiased color of the image at uv.
vec3 fxaa(vec2 uv)
{
    // 1. Calculate the size of a single texel automatically
    // textureSize is available in version 130+, so it works great in 430
    ivec2 size = textureSize(screenTexture, 0);
    vec2 inverseScreenSize = 1.0 / vec2(size);

    vec3 rgbM = texture(screenTexture, uv).xyz;

    // 2. Sampling neighbor pixels (NorthWest, NorthEast, SouthWest, SouthEast)
    vec3 rgbNW = texture(screenTexture, uv + (vec2(-1.0, -1.0) * inverseScreenSize)).xyz;
    vec3 rgbNE = texture(screenTexture, uv + (vec2(1.0, -1.0) * inverseScreenSize)).xyz;
    vec3 rgbSW = texture(screenTexture, uv + (vec2(-1.0, 1.0) * inverseScreenSize)).xyz;
    vec3 rgbSE = texture(screenTexture, uv + (vec2(1.0, 1.0) * inverseScreenSize)).xyz;

    // 3. Convert to Luma (Grayscale) for edge detection
    // Luma weights based on human perception
    vec3 luma = vec3(0.299, 0.587, 0.114);

    float lumaNW = dot(rgbNW, luma);
    float lumaNE = dot(rgbNE, luma);
    float lumaSW = dot(rgbSW, luma);
    float lumaSE = dot(rgbSE, luma);
    float lumaM = dot(rgbM, luma);

    // 4. Determine local contrast range
    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));

    // 5. Calculate gradient direction
    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y = ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    // 6. Scale direction to reduce artifacts on low contrast areas
    float dirReduce = max(
            (lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * FXAA_REDUCE_MUL),
            FXAA_REDUCE_MIN);

    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);

    dir = min(vec2(FXAA_SPAN_MAX, FXAA_SPAN_MAX),
            max(vec2(-FXAA_SPAN_MAX, -FXAA_SPAN_MAX),
                dir * rcpDirMin)) * inverseScreenSize;

    // 7. Perform the blur samples along the calculated direction
    vec3 rgbA = (1.0 / 2.0) * (
            texture(screenTexture, uv + dir * (1.0 / 3.0 - 0.5)).xyz +
                texture(screenTexture, uv + dir * (2.0 / 3.0 - 0.5)).xyz);

    vec3 rgbB = rgbA * (1.0 / 2.0) + (1.0 / 4.0) * (
                texture(screenTexture, uv + dir * (0.0 / 3.0 - 0.5)).xyz +
                    texture(screenTexture, uv + dir * (3.0 / 3.0 - 0.5)).xyz);

    float lumaB = dot(rgbB, luma);

    // 8. Final selection: if the heavily blurred version (B) goes outside the
    // local contrast range, it's wrong—use the lighter blur (A).
    if ((lumaB < lumaMin) || (lumaB > lumaMax)) {
        return rgbA;
    }
    return rgbB;
}

void main()
{
    // Window pixel size in texture coordinates, and in texels of the image.
    vec2 pixel = abs(vec2(dFdx(fragTexCoord.x), dFdy(fragTexCoord.y)));
    float texels = pixel.x * float(textureSize(screenTexture, 0).x);
    if (texels < 1.01) {
        FragColor = vec4(fxaa(fragTexCoord), 1.0);
        return;
    }
    // The image is larger than the window (WorldEnvironment::renderScale, up
    // to 2): average the four quarters of the pixel.
    vec2 q = pixel * 0.25;
    FragColor = vec4(0.25 * (fxaa(fragTexCoord + vec2(-q.x, -q.y)) +
                             fxaa(fragTexCoord + vec2(q.x, -q.y)) +
                             fxaa(fragTexCoord + vec2(-q.x, q.y)) +
                             fxaa(fragTexCoord + vec2(q.x, q.y))), 1.0);
}
