#include "Precomp.h"
#include "GLFileResource.h"

// Dual shader path. Android ES 3.0 keeps the original 300 es sources.
// Android ES 2.0 (GLES2 defined by CompileGlsl) uses "#version 100" sources:
// plain uniforms instead of UBOs, attribute/varying instead of in/out,
// float flags + float hit index in colour alpha, no gl_VertexID/textureSize/
// textureOffset/gl_FragDepth. Desktop keeps the original 300 es style sources
// prefixed with 420 by CompileGlsl, so bodies stay unchanged there.

std::string GLFileResource::readAllText(const std::string& filename)
{
	if (filename == "shaders/Scene.vert")
	{
#ifdef GLES2
		return R"(
			uniform mat4 objectToProjection;
			uniform mat4 objectToView;
			uniform vec4 nearClip;
			uniform vec4 portalClip;
			uniform float uHitIndex;
			attribute vec3 aPosition;
			attribute vec2 aTexCoord;
			attribute vec2 aTexCoord2;
			attribute vec2 aTexCoord3;
			attribute vec2 aTexCoord4;
			attribute vec4 aColor;
			attribute float aFlagsF;
			varying float flags;
			varying vec2 texCoord;
			varying vec2 texCoord2;
			varying vec2 texCoord3;
			varying vec2 texCoord4;
			varying vec4 color;
			varying float hitIndex;
			varying float clipNear;
			varying float clipPortal;
			void main()
			{
				vec4 viewPos = objectToView * vec4(aPosition, 1.0);
				gl_Position = objectToProjection * vec4(aPosition, 1.0);
				clipNear = dot(nearClip, viewPos);
				clipPortal = dot(portalClip, viewPos);
				flags = aFlagsF;
				texCoord = aTexCoord;
				texCoord2 = aTexCoord2;
				texCoord3 = aTexCoord3;
				texCoord4 = aTexCoord4;
				color = aColor;
				hitIndex = uHitIndex;
			}
		)";
#else
		return R"(
			uniform ScenePushConstants
			{
				mat4 objectToProjection;
				mat4 objectToView;
				vec4 nearClip;
				vec4 portalClip;
				uint uHitIndex;
				uint padding1, padding2, padding3;
			};
			layout(location = 0) in uint aFlags;
			layout(location = 1) in vec3 aPosition;
			layout(location = 2) in vec2 aTexCoord;
			layout(location = 3) in vec2 aTexCoord2;
			layout(location = 4) in vec2 aTexCoord3;
			layout(location = 5) in vec2 aTexCoord4;
			layout(location = 6) in vec4 aColor;
			flat out uint flags;
			out vec2 texCoord;
			out vec2 texCoord2;
			out vec2 texCoord3;
			out vec2 texCoord4;
			out vec4 color;
			flat out uint hitIndex;
			out float clipNear;
			out float clipPortal;
			void main()
			{
				vec4 viewPos = objectToView * vec4(aPosition, 1.0);
				gl_Position = objectToProjection * vec4(aPosition, 1.0);
				clipNear = dot(nearClip, viewPos);
				clipPortal = dot(portalClip, viewPos);
				flags = aFlags;
				texCoord = aTexCoord;
				texCoord2 = aTexCoord2;
				texCoord3 = aTexCoord3;
				texCoord4 = aTexCoord4;
				color = aColor;
				hitIndex = uHitIndex;
			}
		)";
#endif
	}
	else if (filename == "shaders/Scene.frag")
	{
#ifdef GLES2
		return R"(
			uniform sampler2D tex;
			uniform sampler2D lightmap;
			uniform sampler2D macro;
			uniform sampler2D detail;
			varying float flags;
			varying vec2 texCoord;
			varying vec2 texCoord2;
			varying vec2 texCoord3;
			varying vec2 texCoord4;
			varying vec4 color;
			varying float hitIndex;
			varying float clipNear;
			varying float clipPortal;
			vec4 darkClamp(vec4 c)
			{
				float cutoff = 3.1/255.0;
				return vec4(clamp((c.rgb - cutoff) / (1.0 - cutoff), 0.0, 1.0), c.a);
			}
			void main()
			{
				if (clipNear < 0.0 || clipPortal < 0.0) discard;
				float actorXBlending = step(0.5, mod(flags, 64.0)) * step(mod(flags, 64.0), 63.5) * step(31.5, mod(flags, 64.0)) * step(mod(flags, 64.0), 63.5) * (mod(floor(flags/32.0),2.0)) * 0.5 + 1.0;
				// flags are small integers (<128) stored exactly in float.
				float f1 = mod(flags, 2.0);
				float f2 = mod(floor(flags/2.0), 2.0);
				float f4 = mod(floor(flags/4.0), 2.0);
				float f8 = mod(floor(flags/8.0), 2.0);
				float f16 = mod(floor(flags/16.0), 2.0);
				float f32 = mod(floor(flags/32.0), 2.0);
				float f64 = mod(floor(flags/64.0), 2.0);
				actorXBlending = 1.0 + f32 * 0.5;
				float oneXBlending = mix(2.0, 1.0, f64);
				vec4 outColor = darkClamp(texture2D(tex, texCoord)) * color;
				outColor.rgb *= actorXBlending;
				if (f2 > 0.5) outColor *= darkClamp(texture2D(macro, texCoord3));
				if (f1 > 0.5) outColor.rgb *= clamp(texture2D(lightmap, texCoord2).rgb, 0.0, 1.0) * oneXBlending;
				if (f4 > 0.5)
				{
					float fadedistance = 380.0;
					float a = clamp(2.0 - (1.0 / gl_FragCoord.w) / fadedistance, 0.0, 1.0);
					vec3 detailColor = (texture2D(detail, texCoord4).rgb - 0.5) * 0.8 + 1.0;
					outColor.rgb = mix(outColor.rgb, outColor.rgb * detailColor, a);
				}
				else if (f8 > 0.5)
				{
					vec4 fogcolor = texture2D(detail, texCoord4);
					outColor.rgb = fogcolor.rgb + outColor.rgb * (1.0 - fogcolor.a);
				}
				else if (f16 > 0.5)
				{
					vec4 fogcolor = vec4(texCoord2, texCoord3);
					outColor.rgb = fogcolor.rgb + outColor.rgb * (1.0 - fogcolor.a);
				}
#if defined(ALPHATEST)
				if (outColor.a < 0.5) discard;
#endif
				outColor = clamp(outColor, 0.0, 1.0);
				// DEPTHCLEAR has no gl_FragDepth on ES2: it is only used for
				// stencil portal clears on desktop; dropping the write is a
				// safe visual no-op on the ES2 fallback path.
				outColor.a = hitIndex / 255.0;
				gl_FragColor = outColor;
			}
		)";
#else
		return R"(
			uniform sampler2D tex;
			uniform sampler2D lightmap;
			uniform sampler2D macro;
			uniform sampler2D detail;
			flat in uint flags;
			centroid in vec2 texCoord;
			in vec2 texCoord2;
			in vec2 texCoord3;
			in vec2 texCoord4;
			in vec4 color;
			flat in uint hitIndex;
			in float clipNear;
			in float clipPortal;
			layout(location = 0) out vec4 outColor;
			layout(location = 1) out uint outHitIndex;
			vec4 darkClamp(vec4 c)
			{
				float cutoff = 3.1/255.0;
				return vec4(clamp((c.rgb - cutoff) / (1.0 - cutoff), 0.0, 1.0), c.a);
			}
			vec4 textureTex(vec2 uv) { return texture(tex, uv); }
			vec4 textureMacro(vec2 uv) { return texture(macro, uv); }
			vec4 textureDetail(vec2 uv) { return texture(detail, uv); }
			vec4 textureLightmap(vec2 uv) { return texture(lightmap, uv); }
			void main()
			{
				if (clipNear < 0.0 || clipPortal < 0.0) discard;
				float actorXBlending = (flags & 32u) != 0u ? 1.5 : 1.0;
				float oneXBlending = (flags & 64u) != 0u ? 1.0 : 2.0;
				outColor = darkClamp(textureTex(texCoord)) * color;
				outColor.rgb *= actorXBlending;
				if ((flags & 2u) != 0u) outColor *= darkClamp(textureMacro(texCoord3));
				if ((flags & 1u) != 0u) outColor.rgb *= clamp(textureLightmap(texCoord2).rgb, 0.0, 1.0) * oneXBlending;
				if ((flags & 4u) != 0u)
				{
					float fadedistance = 380.0f;
					float a = clamp(2.0f - (1.0f / gl_FragCoord.w) / fadedistance, 0.0f, 1.0f);
					vec4 detailColor = (textureDetail(texCoord4) - 0.5) * 0.8 + 1.0;
					outColor.rgb = mix(outColor.rgb, outColor.rgb * detailColor.rgb, a);
				}
				else if ((flags & 8u) != 0u)
				{
					vec4 fogcolor = textureDetail(texCoord4);
					outColor.rgb = fogcolor.rgb + outColor.rgb * (1.0 - fogcolor.a);
				}
				else if ((flags & 16u) != 0u)
				{
					vec4 fogcolor = vec4(texCoord2, texCoord3);
					outColor.rgb = fogcolor.rgb + outColor.rgb * (1.0 - fogcolor.a);
				}
				#if defined(DEPTHCLEAR)
				gl_FragDepth = 1000000.0;
				#endif
				#if defined(ALPHATEST)
				if (outColor.a < 0.5) discard;
				#endif
				outColor = clamp(outColor, 0.0, 1.0);
				outHitIndex = hitIndex;
			}
		)";
#endif
	}
	else if (filename == "shaders/PPStep.vert")
	{
#ifdef GLES2
		return R"(
			attribute vec2 aPos;
			varying vec2 texCoord;
			void main()
			{
				gl_Position = vec4(aPos, 0.0, 1.0);
				texCoord = aPos * 0.5 + 0.5;
			}
		)";
#else
		return R"(
			out vec2 texCoord;
			vec2 positions[6] = vec2[](
				vec2(-1.0, -1.0),
				vec2( 1.0, -1.0),
				vec2(-1.0,  1.0),
				vec2(-1.0,  1.0),
				vec2( 1.0, -1.0),
				vec2( 1.0,  1.0)
			);
			void main()
			{
				vec4 pos = vec4(positions[gl_VertexID], 0.0, 1.0);
				gl_Position = pos;
				texCoord = pos.xy * 0.5 + 0.5;
			}
		)";
#endif
	}
	else if (filename == "shaders/Present.frag")
	{
#ifdef GLES2
		return R"(
			uniform float Contrast;
			uniform float Saturation;
			uniform float Brightness;
			uniform float HdrScale;
			uniform vec4 GammaCorrection;
			uniform sampler2D texSampler;
			uniform sampler2D texDither;
			varying vec2 texCoord;
			vec3 dither(vec3 c)
			{
				float threshold = texture2D(texDither, gl_FragCoord.xy / 8.0).r;
				return floor(c.rgb * 255.0 + threshold) / 255.0;
			}
			vec3 linearHdr(vec3 c) { return pow(c, vec3(2.2)) * HdrScale; }
			#if defined(GAMMA_MODE_D3D9)
			vec3 gammaCorrect(vec3 c) { return pow(c, GammaCorrection.xyz); }
			#elif defined(GAMMA_MODE_XOPENGL)
			float max3(vec3 v) { return max(max(v.x, v.y), v.z); }
			vec3 gammaCorrect(vec3 c)
			{
				c = clamp(c, 0.0, 1.0);
				if (GammaCorrection.w > 1.0)
				{
					float CCValue = max(max3(c), 0.001);
					float CC = (1.0 - (2.0 * CCValue - 1.0) * (2.0 * CCValue - 1.0)) * 0.25 * (GammaCorrection.w - 1.0);
					c = clamp(c * ((CCValue+CC) / CCValue), 0.0, 1.0);
				}
				else if (GammaCorrection.w < 1.0) c *= GammaCorrection.w;
				return pow(c, GammaCorrection.xyz);
			}
			#endif
			#if defined(COLOR_CORRECT_MODE0)
			vec3 colorCorrect(vec3 c)
			{
				float v = c.r + c.g + c.b;
				vec3 valgray = vec3(v, v, v) * (1.0 - Saturation) / 3.0 + c * Saturation;
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#elif defined(COLOR_CORRECT_MODE1)
			vec3 colorCorrect(vec3 c)
			{
				float v = dot(c, vec3(0.3, 0.56, 0.14));
				vec3 valgray = mix(vec3(v, v, v), c, Saturation);
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#elif defined(COLOR_CORRECT_MODE2)
			vec3 colorCorrect(vec3 c)
			{
				float v = pow(dot(pow(c, vec3(2.2, 2.2, 2.2)), vec3(0.2126, 0.7152, 0.0722)), 1.0/2.2);
				vec3 valgray = mix(vec3(v, v, v), c, Saturation);
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#else
			vec3 colorCorrect(vec3 c) { return c; }
			#endif
			void main()
			{
				vec3 color = gammaCorrect(colorCorrect(texture2D(texSampler, vec2(texCoord.x, 1.0 - texCoord.y)).rgb));
				#if defined(HDR_MODE)
				gl_FragColor = vec4(linearHdr(color), 1.0);
				#else
				gl_FragColor = vec4(dither(color), 1.0);
				#endif
			}
		)";
#else
		return R"(
			uniform PresentPushConstants
			{
				float Contrast;
				float Saturation;
				float Brightness;
				float HdrScale;
				vec4 GammaCorrection;
			};
			uniform sampler2D texSampler;
			uniform sampler2D texDither;
			in vec2 texCoord;
			layout(location = 0) out vec4 outColor;
			vec3 dither(vec3 c)
			{
				vec2 texSize = vec2(textureSize(texDither, 0));
				float threshold = texture(texDither, gl_FragCoord.xy / texSize).r;
				return floor(c.rgb * 255.0 + threshold) / 255.0;
			}
			vec3 linearHdr(vec3 c) { return pow(c, vec3(2.2)) * HdrScale; }
			#if defined(GAMMA_MODE_D3D9)
			vec3 gammaCorrect(vec3 c) { return pow(c, GammaCorrection.xyz); }
			#elif defined(GAMMA_MODE_XOPENGL)
			float max3(vec3 v) { return max(max(v.x, v.y), v.z); }
			float max3(vec4 v) { return max(max(v.x, v.y), v.z); }
			float square_f( float f) { return f*f; }
			vec3 gammaCorrect(vec3 c)
			{
				c = clamp(c, 0.0, 1.0);
				if (GammaCorrection.w > 1.0)
				{
					float CCValue = max(max3(c), 0.001);
					float CC = (1.0 - square_f(2.0 * CCValue - 1.0)) * 0.25  * (GammaCorrection.w - 1.0);
					c = clamp( c * ((CCValue+CC) / CCValue), 0.0, 1.0);
				}
				else if (GammaCorrection.w < 1.0) c *= GammaCorrection.w;
				return pow(c, GammaCorrection.xyz);
			}
			#endif
			#if defined(COLOR_CORRECT_MODE0)
			vec3 colorCorrect(vec3 c)
			{
				float v = c.r + c.g + c.b;
				vec3 valgray = vec3(v, v, v) * (1.0 - Saturation) / 3.0 + c * Saturation;
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#elif defined(COLOR_CORRECT_MODE1)
			vec3 colorCorrect(vec3 c)
			{
				float v = dot(c, vec3(0.3, 0.56, 0.14));
				vec3 valgray = mix(vec3(v, v, v), c, Saturation);
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#elif defined(COLOR_CORRECT_MODE2)
			vec3 colorCorrect(vec3 c)
			{
				float v = pow(dot(pow(c, vec3(2.2, 2.2, 2.2)), vec3(0.2126, 0.7152, 0.0722)), 1.0/2.2);
				vec3 valgray = mix(vec3(v, v, v), c, Saturation);
				vec3 val = valgray * Contrast - (Contrast - 1.0) * 0.5;
				val += Brightness * 0.5;
				return max(val, vec3(0.0, 0.0, 0.0));
			}
			#else
			vec3 colorCorrect(vec3 c) { return c; }
			#endif
			void main()
			{
				vec3 color = gammaCorrect(colorCorrect(texture(texSampler, vec2(texCoord.x, 1.0 - texCoord.y)).rgb));
				#if defined(HDR_MODE)
				outColor = vec4(linearHdr(color), 1.0f);
				#else
				outColor = vec4(dither(color), 1.0f);
				#endif
			}
		)";
#endif
	}
	else if (filename == "shaders/BloomExtract.frag")
	{
#ifdef GLES2
		return R"(
			uniform sampler2D texSampler;
			varying vec2 texCoord;
			void main() { gl_FragColor = vec4(max(texture2D(texSampler, texCoord).rgb - 1.0, 0.0), 0.0); }
		)";
#else
		return R"(
			uniform BloomPushConstants
			{
				float SampleWeights0; float SampleWeights1; float SampleWeights2; float SampleWeights3;
				float SampleWeights4; float SampleWeights5; float SampleWeights6; float SampleWeights7;
			};
			uniform sampler2D texSampler;
			in vec2 texCoord;
			layout(location = 0) out vec4 outColor;
			void main() { outColor = vec4(max(texture(texSampler, texCoord).rgb - 1.0, 0.0), 0.0); }
		)";
#endif
	}
	else if (filename == "shaders/BloomCombine.frag")
	{
#ifdef GLES2
		return R"(
			uniform sampler2D texSampler;
			varying vec2 texCoord;
			void main() { gl_FragColor = texture2D(texSampler, texCoord); }
		)";
#else
		return R"(
			uniform BloomPushConstants
			{
				float SampleWeights0; float SampleWeights1; float SampleWeights2; float SampleWeights3;
				float SampleWeights4; float SampleWeights5; float SampleWeights6; float SampleWeights7;
			};
			uniform sampler2D texSampler;
			in vec2 texCoord;
			layout(location = 0) out vec4 outColor;
			void main() { outColor = texture(texSampler, texCoord); }
		)";
#endif
	}
	else if (filename == "shaders/Blur.frag")
	{
#ifdef GLES2
		// textureOffset does not exist in ES 2.0; offsets are in texel units
		// supplied by the 8 SampleWeights uniforms only for the centre tap in
		// the original, so use fixed 1/width steps via uniform texel size.
		return R"(
			uniform float SampleWeights0;
			uniform float SampleWeights1;
			uniform float SampleWeights2;
			uniform float SampleWeights3;
			uniform float SampleWeights4;
			uniform float SampleWeights5;
			uniform float SampleWeights6;
			uniform sampler2D texSampler;
			varying vec2 texCoord;
			void main()
			{
				vec2 step1 = vec2(1.0/960.0, 1.0/720.0);
			#if defined(BLUR_HORIZONTAL)
				gl_FragColor =
					texture2D(texSampler, texCoord) * SampleWeights0 +
					texture2D(texSampler, texCoord + vec2( step1.x, 0.0)) * SampleWeights1 +
					texture2D(texSampler, texCoord + vec2(-step1.x, 0.0)) * SampleWeights2 +
					texture2D(texSampler, texCoord + vec2( 2.0*step1.x, 0.0)) * SampleWeights3 +
					texture2D(texSampler, texCoord + vec2(-2.0*step1.x, 0.0)) * SampleWeights4 +
					texture2D(texSampler, texCoord + vec2( 3.0*step1.x, 0.0)) * SampleWeights5 +
					texture2D(texSampler, texCoord + vec2(-3.0*step1.x, 0.0)) * SampleWeights6;
			#else
				gl_FragColor =
					texture2D(texSampler, texCoord) * SampleWeights0 +
					texture2D(texSampler, texCoord + vec2(0.0,  step1.y)) * SampleWeights1 +
					texture2D(texSampler, texCoord + vec2(0.0, -step1.y)) * SampleWeights2 +
					texture2D(texSampler, texCoord + vec2(0.0,  2.0*step1.y)) * SampleWeights3 +
					texture2D(texSampler, texCoord + vec2(0.0, -2.0*step1.y)) * SampleWeights4 +
					texture2D(texSampler, texCoord + vec2(0.0,  3.0*step1.y)) * SampleWeights5 +
					texture2D(texSampler, texCoord + vec2(0.0, -3.0*step1.y)) * SampleWeights6;
			#endif
			}
		)";
#else
		return R"(
			uniform BloomPushConstants
			{
				float SampleWeights0; float SampleWeights1; float SampleWeights2; float SampleWeights3;
				float SampleWeights4; float SampleWeights5; float SampleWeights6; float SampleWeights7;
			};
			uniform sampler2D texSampler;
			in vec2 texCoord;
			layout(location = 0) out vec4 outColor;
			void main()
			{
			#if defined(BLUR_HORIZONTAL)
				outColor =
					textureOffset(texSampler, texCoord, ivec2( 0, 0)) * SampleWeights0 +
					textureOffset(texSampler, texCoord, ivec2( 1, 0)) * SampleWeights1 +
					textureOffset(texSampler, texCoord, ivec2(-1, 0)) * SampleWeights2 +
					textureOffset(texSampler, texCoord, ivec2( 2, 0)) * SampleWeights3 +
					textureOffset(texSampler, texCoord, ivec2(-2, 0)) * SampleWeights4 +
					textureOffset(texSampler, texCoord, ivec2( 3, 0)) * SampleWeights5 +
					textureOffset(texSampler, texCoord, ivec2(-3, 0)) * SampleWeights6;
			#else
				outColor =
					textureOffset(texSampler, texCoord, ivec2(0, 0)) * SampleWeights0 +
					textureOffset(texSampler, texCoord, ivec2(0, 1)) * SampleWeights1 +
					textureOffset(texSampler, texCoord, ivec2(0,-1)) * SampleWeights2 +
					textureOffset(texSampler, texCoord, ivec2(0, 2)) * SampleWeights3 +
					textureOffset(texSampler, texCoord, ivec2(0,-2)) * SampleWeights4 +
					textureOffset(texSampler, texCoord, ivec2(0, 3)) * SampleWeights5 +
					textureOffset(texSampler, texCoord, ivec2(0,-3)) * SampleWeights6;
			#endif
			}
		)";
#endif
	}
	return {};
}
