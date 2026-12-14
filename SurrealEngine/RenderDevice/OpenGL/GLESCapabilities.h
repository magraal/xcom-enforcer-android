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
		std::string Version;
		std::string Renderer;
	};

	inline Capabilities& Get()
	{
		// One instance for all translation units (C++17 inline function statics).
		static Capabilities caps;
		return caps;
	}

	inline bool HasExtension(const char* name)
	{
		const char* ext = (const char*)glGetString(GL_EXTENSIONS);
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
		return;
#else
		const char* version = (const char*)glGetString(GL_VERSION);
		const char* renderer = (const char*)glGetString(GL_RENDERER);
		caps.Version = version ? version : "";
		caps.Renderer = renderer ? renderer : "";

		// "OpenGL ES 3.2 ..." - the numbers follow the API name.
		size_t pos = caps.Version.find("OpenGL ES ");
		if (pos != std::string::npos)
			sscanf(caps.Version.c_str() + pos + 10, "%d.%d", &caps.Major, &caps.Minor);
		else
			caps.Major = 2; // Unknown API: assume the oldest OpenGL ES.

		GLint maxTextureSize = 0;
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
		caps.MaxTextureSize = maxTextureSize > 0 ? maxTextureSize : 2048;

		bool es3 = caps.Major >= 3;
		if (es3)
		{
			GLint maxSamples = 0;
			glGetIntegerv(0x8D57, &maxSamples); // GL_MAX_SAMPLES
			caps.MaxSamples = maxSamples > 0 ? maxSamples : 0;
		}

		bool es31 = es3 && (caps.Major > 3 || caps.Minor >= 1);
		caps.MultisampleTextures = es31 && caps.MaxSamples >= 2;
		caps.PackedDepthStencil = es3 || HasExtension("OES_packed_depth_stencil");
		caps.BGRAUpload = es3 || HasExtension("EXT_texture_format_BGRA8888");
		caps.S3TC = HasExtension("EXT_texture_compression_s3tc");
#endif
	}
}
