#pragma once

#include "gl_load/gl_load.h"
#include <cstring>
#include <cstdio>
#include <string>

// What the current OpenGL ES context can do. The renderer asks here instead of
// assuming that every phone has the same GPU features. Fill it once, right
// after the context becomes current and the entry points are loaded.
namespace GLES
{
	struct Capabilities
	{
		bool Initialized = false;
		int Major = 0;
		int Minor = 0;
		int MaxTextureSize = 2048;
		int MaxSamples = 0;
		bool MultisampleTextures = false; // glTexImage2DMultisample needs GLES 3.1
		bool PackedDepthStencil = false;  // GLES 3.0 or OES_packed_depth_stencil
		bool BGRAUpload = false;          // GLES 3.0 or EXT_texture_format_BGRA8888
		bool S3TC = false;                // EXT_texture_compression_s3tc
		bool VertexArrays = false;        // GLES 3.0 or OES_vertex_array_object
		bool SamplerObjects = false;      // GLES 3.0 core
		bool MultipleRenderTargets = false; // GLES 3.0 core (glDrawBuffers)
		bool UniformBuffers = false;      // GLES 3.0 core (UBOs do not exist in ES 2.0)
		bool NPOTRepeat = false;          // GLES 3.0 core or OES_texture_npot
		bool MirroredRepeat = false;      // GLES 3.0 core or OES_texture_mirrored_repeat
		bool Anisotropy = false;          // EXT_texture_filter_anisotropic
		float MaxAnisotropy = 1.0f;
		int MaxTextureUnits = 8;
		std::string Version;
		std::string Renderer;
	};

	inline Capabilities& Get()
	{
		// One instance for all translation units (C++17 inline function statics).
		static Capabilities caps;
		return caps;
	}

	inline bool IsPow2(int v) { return v > 0 && (v & (v - 1)) == 0; }

	inline bool HasExtension(const char* name)
	{
		// GLES 3.x deprecates glGetString(GL_EXTENSIONS) (NULL on strict
		// drivers). Query the indexed list there when available.
		const Capabilities& caps0 = Get();
		if (caps0.Major >= 3 && glGetStringi && glGetIntegerv)
		{
			GLint count = 0;
			glGetIntegerv(0x8D33 /* GL_NUM_EXTENSIONS */, &count);
			for (GLint i = 0; i < count; i++)
			{
				const char* e = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)i);
				if (e && strcmp(e, name) == 0) return true;
			}
			return false;
		}
		const char* ext = glGetString ? (const char*)glGetString(GL_EXTENSIONS) : nullptr;
		if (!ext) return false;

		size_t len = strlen(name);
		const char* found = strstr(ext, name);
		while (found)
		{
			// Match whole words only: "OES_foo" must not match "MESA_OES_foo".
			bool startsWord = found == ext || found[-1] == ' ';
			bool endsWord = found[len] == ' ' || found[len] == '\0';
			if (startsWord && endsWord)
				return true;
			found = strstr(found + 1, name);
		}
		return false;
	}

	inline void Init()
	{
		Capabilities& caps = Get();
		if (caps.Initialized)
			return;
		caps.Initialized = true;

#ifndef __ANDROID__
		// Desktop OpenGL has all of these features. Keep the old behaviour.
		caps.Major = 3;
		caps.Minor = 3;
		caps.MaxTextureSize = 16384;
		caps.MaxSamples = 8;
		caps.MultisampleTextures = true;
		caps.PackedDepthStencil = true;
		caps.BGRAUpload = true;
		caps.S3TC = true;
		caps.VertexArrays = true;
		caps.SamplerObjects = true;
		caps.MultipleRenderTargets = true;
		caps.UniformBuffers = true;
		caps.NPOTRepeat = true;
		caps.MirroredRepeat = true;
		caps.Anisotropy = true;
		caps.MaxAnisotropy = 16.0f;
		return;
#else
		const char* version = glGetString ? (const char*)glGetString(GL_VERSION) : nullptr;
		const char* renderer = glGetString ? (const char*)glGetString(GL_RENDERER) : nullptr;
		caps.Version = version ? version : "";
		caps.Renderer = renderer ? renderer : "";

		// "OpenGL ES 3.2 ..." - the numbers follow the API name.
		size_t pos = caps.Version.find("OpenGL ES ");
		if (pos != std::string::npos)
			sscanf(caps.Version.c_str() + pos + 10, "%d.%d", &caps.Major, &caps.Minor);
		else
			caps.Major = 2; // Unknown API: assume the oldest OpenGL ES.

		GLint maxTextureSize = 0;
		if (glGetIntegerv)
		{
			glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
			GLint units = 0;
			glGetIntegerv(0x8872 /* GL_MAX_TEXTURE_IMAGE_UNITS */, &units);
			if (units > 0) caps.MaxTextureUnits = units;
		}
		caps.MaxTextureSize = maxTextureSize > 0 ? maxTextureSize : 2048;

		bool es3 = caps.Major >= 3;
		if (es3)
		{
			GLint maxSamples = 0;
			glGetIntegerv(0x8D57, &maxSamples); // GL_MAX_SAMPLES
			caps.MaxSamples = maxSamples > 0 ? maxSamples : 0;
		}

		bool es31 = es3 && (caps.Major > 3 || caps.Minor >= 1);
		caps.MultisampleTextures = es31 && caps.MaxSamples >= 2 && glTexImage2DMultisample != nullptr;
		caps.PackedDepthStencil = es3 || HasExtension("OES_packed_depth_stencil");
		caps.BGRAUpload = es3 || HasExtension("EXT_texture_format_BGRA8888");
		caps.S3TC = HasExtension("EXT_texture_compression_s3tc");
		// ES 3.0 core VAOs only. The ES 2.0 shader uses a float flag
		// attribute and plain attribute pointers, so the ES 2.0 path always
		// rebinds attributes per draw. This also avoids null VAO entry points
		// on phones that only advertise the OES extension.
		caps.VertexArrays = es3 && glGenVertexArrays != nullptr;
		caps.SamplerObjects = es3 && glGenSamplers != nullptr;
		caps.MultipleRenderTargets = es3 && glDrawBuffers != nullptr;
		caps.UniformBuffers = es3;
		caps.NPOTRepeat = es3 || HasExtension("OES_texture_npot");
		caps.MirroredRepeat = es3 || HasExtension("OES_texture_mirrored_repeat");
		caps.Anisotropy = HasExtension("EXT_texture_filter_anisotropic");
		if (caps.Anisotropy && glGetFloatv)
		{
			GLfloat m = 1.0f;
			glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &m);
			caps.MaxAnisotropy = m > 0 ? m : 1.0f;
		}
		if (caps.Major < 2) caps.Major = 2;
#endif
	}
}
