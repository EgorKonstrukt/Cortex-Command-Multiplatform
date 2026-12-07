#version 330 core

in vec2 textureUV;

out vec4 FragColor;

uniform sampler2D rteTexture;
uniform vec2 rteTextureSize;
uniform vec2 rteOutputSize;

// Sharp bilinear upscale. Texel interiors sample the texel center exactly, and the
// bilinear ramp is confined to one output pixel around each texel edge. This removes
// the blocky look of nearest-neighbor without blurring the whole image like bilinear.
vec2 SharpBilinearUV(vec2 uv) {
	vec2 scale = max(rteOutputSize / rteTextureSize, vec2(1.0));
	vec2 texel = uv * rteTextureSize;
	vec2 texelFraction = fract(texel);
	vec2 sharpened = clamp((texelFraction - 0.5) * scale + 0.5, 0.0, 1.0);
	return (floor(texel) + sharpened) / rteTextureSize;
}

void main() {
	FragColor = texture(rteTexture, SharpBilinearUV(textureUV));
}
