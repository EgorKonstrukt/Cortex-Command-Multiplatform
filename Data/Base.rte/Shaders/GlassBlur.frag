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
		// Separable Gaussian equivalent to the previous 11-tap sigma = 2.5 kernel, folded into 6 bilinear fetches.
		// The centre and +/-1 taps share two linear samples at +/-0.64896 d (weights 0.23330 each); taps (+2,+3) fold into one
		// sample at +2.40121 d (weight 0.19890) and its mirror; taps (+4,+5) fold into +4.32743 d (weight 0.06780) and its mirror.
		// At spread 1.0 (one tap step = one texel) this reproduces the 11-tap weights exactly with GL_LINEAR filtering.
		vec2 d = rteBlurStep * rteBlurSpread;
		vec3 color = texture(rteTexture, textureUV + d * 0.64896).rgb * 0.23330;
		color += texture(rteTexture, textureUV - d * 0.64896).rgb * 0.23330;
		color += texture(rteTexture, textureUV + d * 2.40121).rgb * 0.19890;
		color += texture(rteTexture, textureUV - d * 2.40121).rgb * 0.19890;
		color += texture(rteTexture, textureUV + d * 4.32743).rgb * 0.06780;
		color += texture(rteTexture, textureUV - d * 4.32743).rgb * 0.06780;
		FragColor = vec4(color, 1.0);
	}
}
