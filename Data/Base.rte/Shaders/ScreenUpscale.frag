#version 330 core

in vec2 textureUV;

out vec4 FragColor;

uniform sampler2D rteTexture;
uniform vec2 rteTextureSize;
uniform vec2 rteOutputSize;

// Sharp bilinear upscale. Texel interiors sample the texel center exactly, and the
// bilinear ramp is confined to one output pixel around each texel edge.
//
// Per axis, a texel covers `scale` output pixels. With x the position inside the
// texel in output pixels, the sample position within the texel is:
//   x                     in the first half output pixel after an edge
//   0.5                   in the flat interior
//   1 - (scale - x)       in the last half output pixel before an edge
vec2 SharpBilinearUV(vec2 uv) {
	vec2 scale = max(rteOutputSize / rteTextureSize, vec2(1.0));
	vec2 texel = uv * rteTextureSize;
	vec2 positionInTexel = fract(texel) * scale;
	vec2 samplePos = clamp(positionInTexel, 0.0, 0.5) + clamp(positionInTexel - (scale - 0.5), 0.0, 0.5);
	return (floor(texel) + samplePos) / rteTextureSize;
}

void main() {
	FragColor = texture(rteTexture, SharpBilinearUV(textureUV));
}
