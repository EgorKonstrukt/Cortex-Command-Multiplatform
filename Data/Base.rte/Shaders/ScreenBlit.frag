#version 330 core

in vec2 textureUV;

out vec4 FragColor;

uniform sampler2D rteTexture;
uniform sampler2D rteGUITexture;
uniform sampler2D rteLowGuiTexture;
uniform sampler2D rteBlurTexture;
uniform int rteUseLowGui;
uniform int rteGlassEnabled;
uniform float rteUITime;
uniform int rteAA;

vec4 textureAA(sampler2D tex, vec2 uv) {
	vec2 texsize = vec2(textureSize(tex, 0));
	vec2 uv_texspace = uv * texsize;
	vec2 seam = floor(uv_texspace + .5);
	uv_texspace = (uv_texspace - seam) / fwidth(uv_texspace) + seam;
	uv_texspace = clamp(uv_texspace, seam - .5, seam + .5);
	return texture(tex, uv_texspace / texsize);
}

// rteAA is set by the renderer only when every sampled texture maps 1:1 onto destination pixels; plain sampling is exact there.
vec4 sampleScreenTexture(sampler2D tex, vec2 uv) {
	if (rteAA != 0) {
		return textureAA(tex, uv);
	}
	return texture(tex, uv);
}

vec4 blendOver(vec4 base, vec4 guiColor) {
	float guiSolid = float((guiColor.r + guiColor.g + guiColor.b) > 0.0);
	float blendRatio = max(guiColor.a, guiSolid);
	return base * (1.0F - blendRatio) + guiColor * blendRatio;
}

void main() {
	vec4 result = sampleScreenTexture(rteTexture, textureUV);
	if (rteUseLowGui != 0) {
		vec4 lowGuiColor = sampleScreenTexture(rteLowGuiTexture, vec2(textureUV.x, -textureUV.y));
		result = blendOver(result, lowGuiColor);
	}
	vec4 guiColor = sampleScreenTexture(rteGUITexture, vec2(textureUV.x, -textureUV.y));

	// GUI pixels with an intermediate alpha byte are glass surfaces: original RGB is the tint, alpha the opacity.
	// Normal UI pixels use alpha 0 or 255 and keep their existing opaque behaviour.
	if (rteGlassEnabled != 0 && guiColor.a > 0.004 && guiColor.a < 0.996) {
		// The scene behind the UI was pre-blurred at quarter resolution with a separable Gaussian (GlassBlur.frag).
		vec3 blurred = texture(rteBlurTexture, textureUV).rgb;
		blurred = mix(blurred, vec3(0.80, 0.85, 0.95), 0.05);

		// Procedural glass animation: a slow diagonal light sweep, faint moving caustics and subtle drifting frost grain.
		float diagonal = textureUV.x + textureUV.y * 0.65;
		float sweepPosition = fract(rteUITime * 0.055) * 2.2 - 0.6;
		float sweepDelta = (diagonal - sweepPosition) * 6.0;
		float sheen = exp(-(sweepDelta * sweepDelta)) * 0.075;
		float caustic = 0.5 + 0.5 * sin(diagonal * 17.0 - rteUITime * 1.15 + textureUV.y * 9.0);
		float breathing = 0.5 + 0.5 * sin(rteUITime * 1.4 + textureUV.x * 4.0 + textureUV.y * 2.5);
		vec2 grainCoord = floor(gl_FragCoord.xy * 0.75);
		float grain = fract(sin(dot(grainCoord, vec2(12.9898, 78.233))) * 43758.5453);
		grain += 0.5 * fract(sin(dot(grainCoord + floor(rteUITime * 4.0), vec2(39.346, 11.135))) * 43758.5453);
		float grainDelta = (grain * 0.6667 - 0.5) * 0.03;
		blurred += vec3(0.78, 0.86, 1.0) * (sheen + caustic * 0.012 + breathing * 0.011) + vec3(grainDelta);

		result.rgb = mix(blurred, guiColor.rgb, guiColor.a);
		result.a = 1.0;
		FragColor = result;
		return;
	}
	FragColor = blendOver(result, guiColor);
}
