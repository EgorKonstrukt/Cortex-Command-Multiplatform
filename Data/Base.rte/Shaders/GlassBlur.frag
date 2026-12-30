#version 330 core

in vec2 textureUV;

out vec4 FragColor;

uniform sampler2D rteTexture;
uniform vec2 rteBlurStep;
uniform int rteBlurMode;
uniform float rteBlurSpread;

void main() {
	if (rteBlurMode == 0) {
		// 4x4 box downsample using four bilinear taps around the destination pixel center.
		vec2 s = rteBlurStep;
		vec3 color = texture(rteTexture, textureUV + vec2(s.x, s.y)).rgb +
			texture(rteTexture, textureUV + vec2(-s.x, s.y)).rgb +
			texture(rteTexture, textureUV + vec2(s.x, -s.y)).rgb +
			texture(rteTexture, textureUV + vec2(-s.x, -s.y)).rgb;
		FragColor = vec4(color * 0.25, 1.0);
	} else {
		// Separable 11-tap Gaussian, sigma = 2.5 quarter-resolution texels (spread keeps blur relative to screen size).
		vec2 d = rteBlurStep * rteBlurSpread;
		vec3 color = texture(rteTexture, textureUV).rgb * 0.1638;
		color += (texture(rteTexture, textureUV + d).rgb + texture(rteTexture, textureUV - d).rgb) * 0.1514;
		color += (texture(rteTexture, textureUV + d * 2.0).rgb + texture(rteTexture, textureUV - d * 2.0).rgb) * 0.1191;
		color += (texture(rteTexture, textureUV + d * 3.0).rgb + texture(rteTexture, textureUV - d * 3.0).rgb) * 0.0798;
		color += (texture(rteTexture, textureUV + d * 4.0).rgb + texture(rteTexture, textureUV - d * 4.0).rgb) * 0.0456;
		color += (texture(rteTexture, textureUV + d * 5.0).rgb + texture(rteTexture, textureUV - d * 5.0).rgb) * 0.0222;
		FragColor = vec4(color, 1.0);
	}
}
