
#include "Precomp.h"
#include "GLRenderDevice.h"
#include "GLCachedTexture.h"
#include "GLESCapabilities.h"
#include "GLFileResource.h"
#include "Utils/UTF16.h"
#include "Utils/Logger.h"
#include "Math/halffloat.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include <surrealwidgets/core/widget.h>
#include <cmath>
#include <ctime>
#include <cstring>
#ifdef __ANDROID__
#include <android/log.h>
#define GL_LOG(...) __android_log_print(ANDROID_LOG_INFO, "XComEnforcer", __VA_ARGS__)
#else
#define GL_LOG(...) ((void)0)
#endif

#ifdef __ANDROID__
// glDrawBuffer and glReadBuffer are desktop GL entry points. Mesa raises
// GL_INVALID_OPERATION (0x1282) when an ES context calls them, which broke
// the present step ("Unlock failed"). The default framebuffer already draws
// and reads GL_BACK, and a bound FBO already uses COLOR_ATTACHMENT0 by
// default, so these calls are not needed on Android.
#undef glDrawBuffer
#undef glReadBuffer
#define glDrawBuffer(x) ((void)0)
#define glReadBuffer(x) ((void)0)
#endif

static Widget* InitGLWidget = nullptr;
extern "C"
{
	void* IntGetProcAddress(const GLubyte* name)
	{
		// No widget (or no name) means no GL entry point can be loaded.
		// Return null so the loader reports failure instead of crashing.
		if (!InitGLWidget || !name) return nullptr;
		return reinterpret_cast<void*>(InitGLWidget->GetGLProcAddress((const char*)name));
	}
}

bool GLRenderDevice::UseES2() const { return GLES::Get().Major < 3; }

GLRenderDevice::GLRenderDevice(Widget* InViewport)
{
	Viewport = InViewport;
#ifdef __ANDROID__
	// Use the real landscape surface size (width > height). The scene
	// buffers, glViewport and the projection aspect all take this size, so
	// the game fills the whole widescreen display with no pillarbox bars
	// and no squished 3D view. Fall back to 960x720 only before the
	// surface reports a size; Lock() adopts the real size every frame.
	{
		int w = Viewport->GetSurfacePixelWidth();
		int h = Viewport->GetSurfacePixelHeight();
		if (w <= 0 || h <= 0)
		{
			w = Viewport->GetNativePixelWidth();
			h = Viewport->GetNativePixelHeight();
		}
		if (w > 0 && h > 0)
		{
			if (w < h) { int t = w; w = h; h = t; }
		}
		else
		{
			w = 960;
			h = 720;
		}
		if (!Init(w, h, true))
			Exception::Throw("Could not init GLRenderDevice");
	}
#else
	if (!Init(Viewport->GetNativePixelWidth(), Viewport->GetNativePixelHeight(), false))
		Exception::Throw("Could not init GLRenderDevice");
#endif
}

GLRenderDevice::~GLRenderDevice()
{
	Exit();
}

int GLRenderDevice::GetSettingsMultisample()
{
	// glTexImage2DMultisample only exists on GLES 3.1+. Requesting MSAA on an
	// older context would call a null entry point, so stay off there.
	if (!GLES::Get().MultisampleTextures)
		return 0;

	switch (AntialiasMode)
	{
	default:
	case 0: return 0;
	case 1: return 2;
	case 2: return 4;
	}
}

bool GLRenderDevice::Init(int NewX, int NewY, bool Fullscreen)
{
	ActiveHdr = Hdr;
	BufferCount = UseVSync ? 2 : 3;

	try
	{
		GL_LOG("GLInit step1 create-context line=%d", __LINE__);
		if (!Viewport)
			throw std::runtime_error("no viewport/widget for GL context");
		Viewport->CreateGLContext();
		GL_LOG("GLInit step2 make-current line=%d", __LINE__);
		Viewport->MakeGLContextCurrent();
		// NOTE: glGetString is not loaded until ogl_LoadFunctions below, so
		// context validity is checked after the loader (step5b), not here.
		GL_LOG("GLInit step3 context-made-current line=%d", __LINE__);

		GL_LOG("GLInit step4 load-entry-points line=%d", __LINE__);
		InitGLWidget = Viewport;
		int result = ogl_LoadFunctions();
		InitGLWidget = nullptr;
#ifdef __ANDROID__
		// Desktop loader lists ES3 entry points that ES2 devices lack.
		// Missing optional entry points must not abort startup.
		GL_LOG("GLInit step4b loader result=%d (non-fatal on Android) line=%d", (int)result, __LINE__);
		if (!glGenBuffers || !glTexImage2D || !glCreateShader || !glGetIntegerv)
			throw std::runtime_error("core ES2 entry points missing after loader");
#else
		if (result == ogl_LOAD_FAILED)
			throw std::runtime_error("ogl_LoadFunctions failed");
#endif

		GL_LOG("GLInit step5b post-load version check line=%d", __LINE__);
		if (!glGetString || !glGetString(GL_VERSION))
			throw std::runtime_error("no GL context current after loader (glGetString(GL_VERSION) null)");
		GL_LOG("GLInit step5 caps line=%d", __LINE__);
		GLES::Init();
		const GLES::Capabilities& caps = GLES::Get();

		LogMessage("GLInit: entry points loaded");
		GL_LOG("GLInit step6 caps version=%s renderer=%s major=%d minor=%d maxTex=%d units=%d msaaTex=%d va=%d samplers=%d mrt=%d ubo=%d npotRepeat=%d line=%d",
			caps.Version.c_str(), caps.Renderer.c_str(), caps.Major, caps.Minor, caps.MaxTextureSize, caps.MaxTextureUnits,
			caps.MultisampleTextures ? 1 : 0, caps.VertexArrays ? 1 : 0, caps.SamplerObjects ? 1 : 0,
			caps.MultipleRenderTargets ? 1 : 0, caps.UniformBuffers ? 1 : 0, caps.NPOTRepeat ? 1 : 0, __LINE__);
		GL_LOG("GLInit step7 drawable %d x %d kernel=%d line=%d", Viewport->GetNativePixelWidth(), Viewport->GetNativePixelHeight(), Viewport->GetNativePixelWidth(), __LINE__);
#ifdef __ANDROID__
		if (caps.Major < 2)
			throw std::runtime_error("OpenGL ES 2.0 or newer is required, device reports: " + caps.Version);
		GL_LOG("GLInit step8 %s path line=%d", caps.Major >= 3 ? "ES3" : "ES2-fallback", __LINE__);
#endif
		GL_LOG("GLInit step9 scene-pass line=%d", __LINE__);
		CreateScenePass();
		GL_LOG("GLInit step10 present-pass line=%d", __LINE__);
		CreatePresentPass();
		GL_LOG("GLInit step11 bloom-pass line=%d", __LINE__);
		CreateBloomPass();

		GL_LOG("GLInit step12 texture-managers line=%d", __LINE__);
		Textures.reset(new GLTextureManager(this));
		Uploads.reset(new GLUploadManager(this));
		GL_LOG("GLInit step13 done line=%d", __LINE__);
	}
	catch (const std::exception& e)
	{
		// Keep the reason in logcat too, so a user report carries the real cause
		// and not only "Could not init GLRenderDevice".
		std::string message = std::string("Could not create opengl renderer: ") + e.what();
		LogMessage(message);
		GL_LOG("%s", message.c_str());
		Exit();
		return false;
	}

	if (!SetRes(NewX, NewY, Fullscreen))
	{
		Exit();
		return false;
	}

	return true;
}

bool GLRenderDevice::SetRes(int NewX, int NewY, bool Fullscreen)
{
	GL_LOG("SetRes begin %d x %d fullscreen=%d line=%d", NewX, NewY, Fullscreen ? 1 : 0, __LINE__);
	if (NewX <= 0 || NewY <= 0)
	{
		GL_LOG("SetRes rejected invalid size %d x %d line=%d", NewX, NewY, __LINE__);
		return false;
	}
	CurrentSizeX = NewX;
	CurrentSizeY = NewY;
	CurrentFullscreen = Fullscreen;

	BufferCount = UseVSync ? 2 : 3;
	ResetGLStateCache();

	GL_LOG("SetRes flush line=%d", __LINE__);
	Flush(1);
	GL_LOG("SetRes end %d x %d line=%d", CurrentSizeX, CurrentSizeY, __LINE__);
	return true;
}

void GLRenderDevice::Exit()
{
	LogMessage("GLDrv: exit called");
	GL_LOG("Exit begin line=%d", __LINE__);
	if (!GLES::Get().Initialized || !glGenBuffers)
	{
		Uploads.reset();
		Textures.reset();
		ScenePass.VertexShader.reset(); ScenePass.FragmentShader.reset();
		ScenePass.FragmentShaderAlphaTest.reset(); ScenePass.FragmentShaderDepthClear.reset();
		ScenePass.ShaderProgram.reset(); ScenePass.ShaderProgramAlphaTest.reset(); ScenePass.ShaderProgramDepthClear.reset();
		ScenePass.InputLayout.reset(); ScenePass.VertexBuffer.reset(); ScenePass.IndexBuffer.reset(); ScenePass.ConstantBuffer.reset();
		for (auto& s : ScenePass.Samplers) s.reset();
		ReleaseSceneBuffers();
		SceneVertices = nullptr; SceneIndexes = nullptr;
		GL_LOG("Exit partial-init safe line=%d", __LINE__);
		return;
	}
	UnmapVertices();

	Uploads.reset();
	Textures.reset();
	ReleasePresentPass();
	ReleaseBloomPass();
	ReleaseScenePass();
	ReleaseSceneBuffers();
}

static int ScaledSceneSize(int value)
{
	// The scene buffer must match the viewport 1:1. Any other scale makes the
	// blit resample the frame, and on GLES that shows up as a zoomed picture.
	return value;
}

void GLRenderDevice::ResizeSceneBuffers(int width, int height, int multisample)
{
#ifdef __ANDROID__
	{
		float scale = std::max(0.75f, std::min(1.0f, RenderScale));
		width = std::max(1, (int)std::lround(width * scale));
		height = std::max(1, (int)std::lround(height * scale));
	}
#endif
	// Never ask for a texture larger than the GPU allows, and never use more
	// samples than the GPU has. Both used to be hard GL errors on old phones.
	const GLES::Capabilities& caps = GLES::Get();
	width = std::max(1, std::min(width, caps.MaxTextureSize));
	height = std::max(1, std::min(height, caps.MaxTextureSize));
	int maxSamples = caps.MultisampleTextures ? std::max(caps.MaxSamples, 1) : 1;
	multisample = std::min(std::max(multisample, 1), maxSamples);

	if (SceneBuffers.Width == width && SceneBuffers.Height == height && multisample == SceneBuffers.Multisample && SceneBuffers.ColorBuffer && SceneBuffers.HitBuffer && SceneBuffers.PPHitBuffer && SceneBuffers.StagingHitBuffer && SceneBuffers.DepthBuffer && SceneBuffers.PPImage[0] && SceneBuffers.PPImage[1])
		return;

	SceneBuffers.Framebuffer.reset();
	SceneBuffers.HitFramebuffer.reset();
	SceneBuffers.PPHitFramebuffer.reset();
	for (int i = 0; i < 2; i++)
	{
		SceneBuffers.PPFramebuffer[i].reset();
		SceneBuffers.PPImage[i].reset();
	}
	SceneBuffers.ColorBuffer.reset();
	SceneBuffers.StagingHitBuffer.reset();
	SceneBuffers.PPHitBuffer.reset();
	SceneBuffers.HitBuffer.reset();
	SceneBuffers.DepthBuffer.reset();

	for (PPBlurLevel& level : SceneBuffers.BlurLevels)
	{
		level.VTexture.reset();
		level.VFramebuffer.reset();
		level.HTexture.reset();
		level.HFramebuffer.reset();
	}

	SceneBuffers.Width = width;
	SceneBuffers.Height = height;
	SceneBuffers.Multisample = multisample;

	SceneBuffers.ColorBuffer = std::make_shared<GLTexture2D>();
	if (SceneBuffers.Multisample > 1)
	{
		glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.ColorBuffer->Handle);
		SetDebugName(SceneBuffers.ColorBuffer, "SceneBuffers.ColorBuffer");
		glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.Multisample, GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, GL_FALSE);
		glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexStorage2DMultisample(SceneBuffers.ColorBuffer) failed");
	}
	else
	{
		glBindTexture(GL_TEXTURE_2D, SceneBuffers.ColorBuffer->Handle);
		SetDebugName(SceneBuffers.ColorBuffer, "SceneBuffers.ColorBuffer");
		// OpenGL ES rejects a sized internal format with the wrong pixel type:
		// GL_RGBA8 needs GL_UNSIGNED_BYTE, not GL_FLOAT (glError=0x1282).
		glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexImage2D(SceneBuffers.ColorBuffer) failed");
	}

	SceneBuffers.HitBuffer = std::make_shared<GLTexture2D>();
	if (SceneBuffers.Multisample > 1)
	{
		glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.HitBuffer->Handle);
		SetDebugName(SceneBuffers.HitBuffer, "SceneBuffers.HitBuffer");
		glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.Multisample, GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, GL_FALSE);
		glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexStorage2DMultisample(SceneBuffers.HitBuffer) failed");
	}
	else
	{
		glBindTexture(GL_TEXTURE_2D, SceneBuffers.HitBuffer->Handle);
		SetDebugName(SceneBuffers.HitBuffer, "SceneBuffers.HitBuffer");
		glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexImage2D(SceneBuffers.HitBuffer) failed");
	}

	SceneBuffers.PPHitBuffer = std::make_shared<GLTexture2D>();
	glBindTexture(GL_TEXTURE_2D, SceneBuffers.PPHitBuffer->Handle);
	SetDebugName(SceneBuffers.PPHitBuffer, "SceneBuffers.PPHitBuffer");
	glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	ThrowIfGLError("glTexImage2D(SceneBuffers.PPHitBuffer) failed");

	// To do: staging buffers can't be textures in OpenGL
	SceneBuffers.StagingHitBuffer = std::make_shared<GLTexture2D>();
	glBindTexture(GL_TEXTURE_2D, SceneBuffers.StagingHitBuffer->Handle);
	SetDebugName(SceneBuffers.StagingHitBuffer, "SceneBuffers.StagingHitBuffer");
	glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	ThrowIfGLError("glTexImage2D(SceneBuffers.StagingHitBuffer) failed");

	SceneBuffers.DepthBuffer = std::make_shared<GLTexture2D>();
	if (SceneBuffers.Multisample > 1)
	{
		glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.DepthBuffer->Handle);
		SetDebugName(SceneBuffers.DepthBuffer, "SceneBuffers.DepthBuffer");
		glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, SceneBuffers.Multisample, GL_DEPTH24_STENCIL8, SceneBuffers.Width, SceneBuffers.Height, GL_FALSE);
		glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexStorage2DMultisample(SceneBuffers.DepthBuffer) failed");
	}
	else
	{
		glBindTexture(GL_TEXTURE_2D, SceneBuffers.DepthBuffer->Handle);
		SetDebugName(SceneBuffers.DepthBuffer, "SceneBuffers.DepthBuffer");
		if (GLES::Get().PackedDepthStencil)
		{
			// 24-bit depth + 8-bit stencil. The OES token values on ES 2.0
			// equal the core GLES 3.0 values. 24-bit depth removes the
			// z-fighting that 16-bit depth shows on large maps, and the
			// stencil store keeps portals correct on ES 2.0 phones.
			glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr);
		}
		else
		{
			// No packed depth-stencil: depth-only attachment. Stencil tests
			// then have no store, but the depth test still works.
			glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, SceneBuffers.Width, SceneBuffers.Height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, nullptr);
		}
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		(void)glGetError();
	}

	for (int i = 0; i < 2; i++)
	{
		SceneBuffers.PPImage[i] = std::make_shared<GLTexture2D>();
		glBindTexture(GL_TEXTURE_2D, SceneBuffers.PPImage[i]->Handle);
		SetDebugName(SceneBuffers.PPImage[i], "SceneBuffers.PPImage");
		glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, SceneBuffers.Width, SceneBuffers.Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexImage2D(SceneBuffers.PPImage) failed");
	}

	SceneBuffers.Framebuffer = std::make_shared<GLFramebuffer>();
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.Framebuffer->Handle);
	SetDebugName(SceneBuffers.Framebuffer, "SceneBuffers.Framebuffer");
	glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, SceneBuffers.ColorBuffer->Handle, 0);
	if (!UseES2() && GLES::Get().MultipleRenderTargets)
		glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, SceneBuffers.HitBuffer->Handle, 0);
	if (GLES::Get().PackedDepthStencil)
		glFramebufferTexture(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, SceneBuffers.DepthBuffer->Handle, 0);
	else
		glFramebufferTexture(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, SceneBuffers.DepthBuffer->Handle, 0);
	(void)glGetError();
	{
		GLenum fbo = glCheckFramebufferStatus(GL_FRAMEBUFFER);
#ifdef __ANDROID__
		if (fbo != GL_FRAMEBUFFER_COMPLETE && GLES::Get().PackedDepthStencil)
		{
			// Some ES 2.0 drivers advertise packed depth-stencil but reject
			// the FBO. Retry with a plain 16-bit depth texture.
			GL_LOG("Scene FBO incomplete with packed depth (0x%x), retrying depth16 line=%d", (unsigned)fbo, __LINE__);
			glBindTexture(GL_TEXTURE_2D, SceneBuffers.DepthBuffer->Handle);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, SceneBuffers.Width, SceneBuffers.Height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, nullptr);
			glFramebufferTexture(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, 0, 0);
			glFramebufferTexture(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, SceneBuffers.DepthBuffer->Handle, 0);
			fbo = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			(void)glGetError();
		}
		if (fbo != GL_FRAMEBUFFER_COMPLETE && !UseES2() && GLES::Get().MultipleRenderTargets)
		{
			// Some drivers reject the second (hit) colour attachment. Drop it so
			// the colour + depth map still renders; hit picking is lost only.
			GL_LOG("Scene FBO incomplete with MRT (0x%x), dropping hit attachment line=%d", (unsigned)fbo, __LINE__);
			glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, 0, 0);
			fbo = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			(void)glGetError();
		}
#endif
		GL_LOG("Scene FBO status=0x%x complete=%d es2=%d line=%d", (unsigned)fbo, fbo == GL_FRAMEBUFFER_COMPLETE ? 1 : 0, UseES2()?1:0, __LINE__);
		if (fbo != GL_FRAMEBUFFER_COMPLETE)
		{
#ifdef __ANDROID__
			// Do not abort: strict drivers may report incomplete for MRT combos
			// Mesa accepts. Clear error and continue; Lock drawbuffers guard
			// prevents MRT use on ES2 anyway.
			(void)glGetError();
#else
			throw std::runtime_error(std::string("Scene framebuffer incomplete: 0x") + std::to_string((unsigned)fbo));
#endif
		}
	}

	SceneBuffers.HitFramebuffer = std::make_shared<GLFramebuffer>();
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.HitFramebuffer->Handle);
	SetDebugName(SceneBuffers.HitFramebuffer, "SceneBuffers.HitFramebuffer");
	glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, SceneBuffers.HitBuffer->Handle, 0);
	ThrowIfGLError("Creating SceneBuffers.HitFramebuffer failed");

	SceneBuffers.PPHitFramebuffer = std::make_shared<GLFramebuffer>();
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPHitFramebuffer->Handle);
	SetDebugName(SceneBuffers.PPHitFramebuffer, "SceneBuffers.PPHitFramebuffer");
	glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, SceneBuffers.PPHitBuffer->Handle, 0);
	ThrowIfGLError("Creating SceneBuffers.PPHitFramebuffer failed");

	for (int i = 0; i < 2; i++)
	{
		SceneBuffers.PPFramebuffer[i] = std::make_shared<GLFramebuffer>();
		glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPFramebuffer[i]->Handle);
		SetDebugName(SceneBuffers.PPFramebuffer[i], "SceneBuffers.PPFramebuffer");
		glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, SceneBuffers.PPImage[i]->Handle, 0);
		ThrowIfGLError("Creating SceneBuffers.PPFramebuffer failed");
	}

	int bloomWidth = width;
	int bloomHeight = height;
	for (PPBlurLevel& level : SceneBuffers.BlurLevels)
	{
		bloomWidth = (bloomWidth + 1) / 2;
		bloomHeight = (bloomHeight + 1) / 2;

		level.VTexture = std::make_shared<GLTexture2D>();
		glBindTexture(GL_TEXTURE_2D, level.VTexture->Handle);
		SetDebugName(level.VTexture, "SceneBuffers.BlurLevels.VTexture");
		glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, bloomWidth, bloomHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexImage2D(SceneBuffers.BlurLevels.VTexture) failed");

		level.HTexture = std::make_shared<GLTexture2D>();
		glBindTexture(GL_TEXTURE_2D, level.HTexture->Handle);
		SetDebugName(level.HTexture, "SceneBuffers.BlurLevels.HTexture");
		glTexImage2D(GL_TEXTURE_2D, 0, UseES2() ? GL_RGBA : GL_RGBA8, bloomWidth, bloomHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		ThrowIfGLError("glTexImage2D(SceneBuffers.BlurLevels.HTexture) failed");

		level.VFramebuffer = std::make_shared<GLFramebuffer>();
		glBindFramebuffer(GL_FRAMEBUFFER, level.VFramebuffer->Handle);
		SetDebugName(level.VFramebuffer, "SceneBuffers.BlurLevels.VFramebuffer");
		glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, level.VTexture->Handle, 0);
		ThrowIfGLError("Creating SceneBuffers.BlurLevels.VFramebuffer failed");

		level.HFramebuffer = std::make_shared<GLFramebuffer>();
		glBindFramebuffer(GL_FRAMEBUFFER, level.HFramebuffer->Handle);
		SetDebugName(level.HFramebuffer, "SceneBuffers.BlurLevels.HFramebuffer");
		glFramebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, level.HTexture->Handle, 0);
		ThrowIfGLError("Creating SceneBuffers.BlurLevels.HFramebuffer failed");

		level.Width = bloomWidth;
		level.Height = bloomHeight;
	}
}

void GLRenderDevice::CreateScenePass()
{
	ScenePass.VertexShader = CreateVertexShader("ScenePass.VertexShader", "shaders/Scene.vert");
	ScenePass.FragmentShader = CreateFragmentShader("ScenePass.PixelShader", "shaders/Scene.frag");
	ScenePass.FragmentShaderAlphaTest = CreateFragmentShader("ScenePass.PixelShaderAlphaTest", "shaders/Scene.frag", { "ALPHATEST" });
	ScenePass.FragmentShaderDepthClear = CreateFragmentShader("ScenePass.PixelShaderDepthClear", "shaders/Scene.frag", { "DEPTHCLEAR" });
	ScenePass.ShaderProgram = CreateProgram("ScenePass.ShaderProgram", ScenePass.VertexShader, ScenePass.FragmentShader);
	ScenePass.ShaderProgramAlphaTest = CreateProgram("ScenePass.ShaderProgramAlphaTest", ScenePass.VertexShader, ScenePass.FragmentShaderAlphaTest);
	ScenePass.ShaderProgramDepthClear = CreateProgram("ScenePass.ShaderProgramDepthClear", ScenePass.VertexShader, ScenePass.FragmentShaderDepthClear);

	CreateSceneSamplers();

	for (int i = 0; i < 4; i++)
	{
		GLRasterizerDesc rasterizerDesc = {};
		rasterizerDesc.CullEnable = false;
		rasterizerDesc.FrontCounterClockwise = false;
		rasterizerDesc.DepthClipEnable = false; // Avoid clipping the weapon. The UE1 engine clips the geometry anyway.
		rasterizerDesc.MultisampleEnable = i == 1;
		rasterizerDesc.DepthBias = i > 1 ? -128 : 0;
		rasterizerDesc.SlopeScaledDepthBias = i > 1 ? -1.0f : 0;
		ScenePass.RasterizerState[i] = CreateRasterizerState(rasterizerDesc);
	}

	for (int i = 0; i < 33; i++)
	{
		GLBlendDesc blendDesc = {};
		blendDesc.IndependentBlendEnable = true;
		blendDesc.RenderTarget[0].BlendEnable = true;
		if (i < 32)
		{
			switch (i & 3)
			{
			case 0: // PF_Translucent
				blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
				blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
				blendDesc.RenderTarget[0].DestBlend = GL_ONE_MINUS_SRC_COLOR;
				blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE_MINUS_SRC_ALPHA;
				break;
			case 1: // PF_Modulated
				blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].SrcBlend = GL_DST_COLOR;
				blendDesc.RenderTarget[0].SrcBlendAlpha = GL_DST_ALPHA;
				blendDesc.RenderTarget[0].DestBlend = GL_SRC_COLOR;
				blendDesc.RenderTarget[0].DestBlendAlpha = GL_SRC_ALPHA;
				break;
			case 2: // PF_Highlighted
				blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
				blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
				blendDesc.RenderTarget[0].DestBlend = GL_ONE_MINUS_SRC_ALPHA;
				blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE_MINUS_SRC_ALPHA;
				break;
			case 3: // Hmm, is it faster to keep the blend mode enabled or to toggle it?
				blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
				blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
				blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
				blendDesc.RenderTarget[0].DestBlend = GL_ZERO;
				blendDesc.RenderTarget[0].DestBlendAlpha = GL_ZERO;
				break;
			}
			if (i & 4) // PF_Invisible
				blendDesc.RenderTarget[0].RenderTargetWriteMask = false;
			else
				blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
		}
		else // PF_SubpixelFont
		{
			blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
			blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
			blendDesc.RenderTarget[0].SrcBlend = GL_CONSTANT_COLOR;
			blendDesc.RenderTarget[0].SrcBlendAlpha = GL_CONSTANT_ALPHA;
			blendDesc.RenderTarget[0].DestBlend = GL_ONE_MINUS_SRC_COLOR;
			blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE_MINUS_SRC_ALPHA;
			blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
		}
		blendDesc.RenderTarget[1].BlendEnable = false;
		blendDesc.RenderTarget[1].RenderTargetWriteMask = true;
		ScenePass.Pipelines[i].BlendState = CreateBlendState(blendDesc);

		GLDepthStencilDesc depthStencilDesc = {};
		depthStencilDesc.DepthEnable = true;
		depthStencilDesc.DepthFunc = GL_LEQUAL;
		if (i & 8) // PF_Occlude
			depthStencilDesc.DepthWriteMask = true;
		else
			depthStencilDesc.DepthWriteMask = false;

		depthStencilDesc.StencilEnable = true;
		depthStencilDesc.StencilMask = 0xff;
		depthStencilDesc.StencilFunc = GL_EQUAL;
		depthStencilDesc.StencilPassOp = GL_KEEP;
		depthStencilDesc.StencilFailOp = GL_KEEP;
		depthStencilDesc.StencilDepthFailOp = GL_KEEP;

		ScenePass.Pipelines[i].DepthStencilState = CreateDepthStencilState(depthStencilDesc);

		if ((i & 16) || i == 32) // PF_Masked or PF_SubpixelFont
			ScenePass.Pipelines[i].ShaderProgram = ScenePass.ShaderProgramAlphaTest.get();
		else
			ScenePass.Pipelines[i].ShaderProgram = ScenePass.ShaderProgram.get();

		ScenePass.Pipelines[i].PrimitiveTopology = GL_TRIANGLES;

		if ((i & 3) == 3 || i == 32)
		{
			ScenePass.Pipelines[i].RasterizerState[0] = ScenePass.RasterizerState[0].get();
			ScenePass.Pipelines[i].RasterizerState[1] = ScenePass.RasterizerState[1].get();
		}
		else
		{
			ScenePass.Pipelines[i].RasterizerState[0] = ScenePass.RasterizerState[2].get();
			ScenePass.Pipelines[i].RasterizerState[1] = ScenePass.RasterizerState[3].get();
		}

		ScenePass.TilePipelines[i] = ScenePass.Pipelines[i];
		ScenePass.TilePipelines[i].RasterizerState[0] = ScenePass.RasterizerState[0].get();
		ScenePass.TilePipelines[i].RasterizerState[1] = ScenePass.RasterizerState[1].get();
	}

	// Stencil pipelines
	for (int i = 0; i < 3; i++)
	{
		GLBlendDesc blendDesc = {};
		blendDesc.IndependentBlendEnable = true;
		blendDesc.RenderTarget[0].BlendEnable = false;
		blendDesc.RenderTarget[0].RenderTargetWriteMask = 0;
		blendDesc.RenderTarget[1].BlendEnable = false;
		blendDesc.RenderTarget[1].RenderTargetWriteMask = 0;
		ScenePass.StencilPipelines[i].BlendState = CreateBlendState(blendDesc);

		GLDepthStencilDesc depthStencilDesc = {};
		depthStencilDesc.DepthEnable = true;
		depthStencilDesc.DepthFunc = (i == 0) ? GL_LEQUAL : GL_ALWAYS;
		depthStencilDesc.DepthWriteMask = (i != 0);

		static const GLenum stencilOps[] = { GL_INCR, GL_DECR, GL_KEEP };
		depthStencilDesc.StencilEnable = true;
		depthStencilDesc.StencilMask = 0xff;
		depthStencilDesc.StencilFunc = GL_EQUAL;
		depthStencilDesc.StencilPassOp = stencilOps[i];
		depthStencilDesc.StencilFailOp = GL_KEEP;
		depthStencilDesc.StencilDepthFailOp = GL_KEEP;

		ScenePass.StencilPipelines[i].DepthStencilState = CreateDepthStencilState(depthStencilDesc);

		ScenePass.StencilPipelines[i].ShaderProgram = i < 2 ? ScenePass.ShaderProgram.get() : ScenePass.ShaderProgramDepthClear.get();
		ScenePass.StencilPipelines[i].PrimitiveTopology = GL_TRIANGLES;
		ScenePass.StencilPipelines[i].RasterizerState[0] = ScenePass.RasterizerState[0].get();
		ScenePass.StencilPipelines[i].RasterizerState[1] = ScenePass.RasterizerState[1].get();
	}

	// Line pipeline
	for (int i = 0; i < 2; i++)
	{
		GLBlendDesc blendDesc = {};
		blendDesc.IndependentBlendEnable = true;
		blendDesc.RenderTarget[0].BlendEnable = true;
		blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
		blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
		blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
		blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
		blendDesc.RenderTarget[0].DestBlend = GL_ONE_MINUS_SRC_ALPHA;
		blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE_MINUS_SRC_ALPHA;
		blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
		blendDesc.RenderTarget[1].BlendEnable = false;
		blendDesc.RenderTarget[1].RenderTargetWriteMask = true;
		ScenePass.LinePipeline[i].BlendState = CreateBlendState(blendDesc);

		GLDepthStencilDesc depthStencilDesc = {};
		depthStencilDesc.DepthEnable = true;
		depthStencilDesc.DepthFunc = GL_LEQUAL;
		depthStencilDesc.DepthWriteMask = true;
		ScenePass.LinePipeline[i].DepthStencilState = CreateDepthStencilState(depthStencilDesc);

		ScenePass.LinePipeline[i].ShaderProgram = ScenePass.ShaderProgram.get();
		ScenePass.LinePipeline[i].PrimitiveTopology = GL_LINES;

		if (i == 0)
		{
			ScenePass.LinePipeline[i].MinDepth = 0.0f;
			ScenePass.LinePipeline[i].MaxDepth = 0.1f;
		}
	}

	// Point pipeline
	for (int i = 0; i < 2; i++)
	{
		GLBlendDesc blendDesc = {};
		blendDesc.IndependentBlendEnable = true;
		blendDesc.RenderTarget[0].BlendEnable = true;
		blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
		blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
		blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
		blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
		blendDesc.RenderTarget[0].DestBlend = GL_ONE_MINUS_SRC_ALPHA;
		blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE_MINUS_SRC_ALPHA;
		blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
		blendDesc.RenderTarget[1].BlendEnable = false;
		blendDesc.RenderTarget[1].RenderTargetWriteMask = true;
		ScenePass.PointPipeline[i].BlendState = CreateBlendState(blendDesc);

		GLDepthStencilDesc depthStencilDesc = {};
		depthStencilDesc.DepthEnable = true;
		depthStencilDesc.DepthFunc = GL_LEQUAL;
		depthStencilDesc.DepthWriteMask = true;
		ScenePass.PointPipeline[i].DepthStencilState = CreateDepthStencilState(depthStencilDesc);

		ScenePass.PointPipeline[i].ShaderProgram = ScenePass.ShaderProgram.get();
		ScenePass.PointPipeline[i].PrimitiveTopology = GL_TRIANGLES;

		if (i == 0)
		{
			ScenePass.PointPipeline[i].MinDepth = 0.0f;
			ScenePass.PointPipeline[i].MaxDepth = 0.1f;
		}
	}

	ScenePass.VertexBuffer = CreateBuffer(GL_ARRAY_BUFFER, GL_STREAM_DRAW, nullptr, SceneVertexBufferSize * sizeof(GLSceneVertex), "ScenePass.VertexBuffer");
	ScenePass.IndexBuffer = CreateBuffer(GL_ELEMENT_ARRAY_BUFFER, GL_STREAM_DRAW, nullptr, SceneIndexBufferSize * sizeof(uint32_t), "ScenePass.IndexBuffer");
	if (!UseES2())
		ScenePass.ConstantBuffer = CreateBuffer(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, nullptr, sizeof(GLScenePushConstants), "ScenePass.ConstantBuffer");
	else
	{
		// ES 2.0 has no UBOs; constants travel as plain uniforms.
		ScenePass.ConstantBuffer = nullptr;
		GLuint prog = ScenePass.ShaderProgram ? ScenePass.ShaderProgram->Handle : 0;
		if (prog && glGetUniformLocation)
		{
			ScenePass.LocObjectToProjection = glGetUniformLocation(prog, "objectToProjection");
			ScenePass.LocObjectToView = glGetUniformLocation(prog, "objectToView");
			ScenePass.LocNearClip = glGetUniformLocation(prog, "nearClip");
			ScenePass.LocPortalClip = glGetUniformLocation(prog, "portalClip");
			ScenePass.LocHitIndex = glGetUniformLocation(prog, "uHitIndex");
		}
	}

	ScenePass.InputLayout = std::make_shared<GLInputLayout>();
	BindSceneLayout();
	if (ScenePass.InputLayout->Handle)
		SetDebugName(ScenePass.InputLayout, "ScenePass.InputLayout");
	GL_LOG("CreateScenePass done es2=%d vao=%u line=%d", UseES2() ? 1 : 0, ScenePass.InputLayout->Handle, __LINE__);
}

void GLRenderDevice::CreateSceneSamplers()
{
	const GLES::Capabilities& caps = GLES::Get();
	for (int i = 0; i < 16; i++)
	{
		// Cache texture-parameter form for ES 2.0 (no sampler objects).
		int dummyMipmapCount = (i >> 2) & 3;
		// Clamp mode = GL_CLAMP_TO_EDGE. GL_MIRROR_CLAMP_TO_EDGE is a desktop
		// token and is invalid on GLES; using it on clamp-bit samplers (font
		// and UI tiles) left the wrap mode at GL_REPEAT on phones, so glyph
		// quads could sample the next atlas cell and text looked clipped.
		GLint addressmode = (i & 2) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
		if (!(i & 2) && !caps.NPOTRepeat)
			addressmode = GL_CLAMP_TO_EDGE; // per-texture NPOT clamp still applied later
		SamplerModeParams[i].MinFilter = (i & 1) ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR;
		SamplerModeParams[i].MagFilter = (i & 1) ? GL_NEAREST : GL_LINEAR;
		SamplerModeParams[i].Wrap = addressmode;
		SamplerModeParams[i].MinLod = (float)dummyMipmapCount;
		SamplerModeParams[i].Anisotropy = ((i & 1) == 0 && caps.Anisotropy) ? std::min(8.0f, caps.MaxAnisotropy) : 1.0f;

		ScenePass.Samplers[i] = std::make_shared<GLSampler>();
		if (!caps.SamplerObjects || !ScenePass.Samplers[i]->Handle)
			continue; // ES 2.0: ApplySamplerState sets params on bound texture.
		glBindSampler(0, ScenePass.Samplers[i]->Handle);
		SetDebugName(ScenePass.Samplers[i], "ScenePass.Samplers");
		GLuint sampler = ScenePass.Samplers[i]->Handle;
		glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, SamplerModeParams[i].MinFilter);
		glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, SamplerModeParams[i].MagFilter);
		if (SamplerModeParams[i].Anisotropy > 1.0f && glSamplerParameterf)
			glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, SamplerModeParams[i].Anisotropy);
		glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, addressmode);
		glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, addressmode);
		glSamplerParameteri(sampler, GL_TEXTURE_WRAP_R, addressmode);
		glSamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, SamplerModeParams[i].MinLod);
		glSamplerParameterf(sampler, GL_TEXTURE_LOD_BIAS, (float)dummyMipmapCount + LODBias);
		(void)glGetError();
	}

	ScenePass.LODBias = LODBias;
}

void GLRenderDevice::ReleaseSceneSamplers()
{
	for (auto& sampler : ScenePass.Samplers)
	{
		sampler.reset();
	}
	ScenePass.LODBias = 0.0f;
}

void GLRenderDevice::UpdateLODBias()
{
	if (ScenePass.LODBias != LODBias)
	{
		ReleaseSceneSamplers();
		CreateSceneSamplers();
	}
}

void GLRenderDevice::ReleaseScenePass()
{
	ScenePass.VertexShader.reset();
	ScenePass.InputLayout.reset();
	ScenePass.VertexBuffer.reset();
	ScenePass.IndexBuffer.reset();
	ScenePass.ConstantBuffer.reset();
	ScenePass.RasterizerState[0].reset();
	ScenePass.RasterizerState[1].reset();
	ScenePass.RasterizerState[2].reset();
	ScenePass.RasterizerState[3].reset();
	ScenePass.ShaderProgram.reset();
	ScenePass.ShaderProgramAlphaTest.reset();
	ScenePass.ShaderProgramDepthClear.reset();
	ReleaseSceneSamplers();
	for (auto& pipeline : ScenePass.Pipelines)
	{
		pipeline.BlendState.reset();
		pipeline.DepthStencilState.reset();
	}
	for (auto& pipeline : ScenePass.TilePipelines)
	{
		pipeline.BlendState.reset();
		pipeline.DepthStencilState.reset();
	}
	for (auto& pipeline : ScenePass.StencilPipelines)
	{
		pipeline.BlendState.reset();
		pipeline.DepthStencilState.reset();
	}
	for (int i = 0; i < 2; i++)
	{
		ScenePass.LinePipeline[i].BlendState.reset();
		ScenePass.LinePipeline[i].DepthStencilState.reset();
		ScenePass.PointPipeline[i].BlendState.reset();
		ScenePass.PointPipeline[i].DepthStencilState.reset();
	}
}

void GLRenderDevice::ReleaseBloomPass()
{
	BloomPass.Extract.reset();
	BloomPass.Combine.reset();
	BloomPass.BlurVertical.reset();
	BloomPass.BlurHorizontal.reset();
	BloomPass.ConstantBuffer.reset();
	BloomPass.AdditiveBlendState.reset();
}

void GLRenderDevice::ReleasePresentPass()
{
	PresentPass.PPStepLayout.reset();
	PresentPass.PPStep.reset();
	PresentPass.PPStepVertexBuffer.reset();
	PresentPass.HitResolve.reset();
	for (auto& shader : PresentPass.Present) shader.reset();
	PresentPass.PresentConstantBuffer.reset();
	PresentPass.DitherTexture.reset();
	PresentPass.BlendState.reset();
	PresentPass.DepthStencilState.reset();
	PresentPass.RasterizerState.reset();
}

void GLRenderDevice::ReleaseSceneBuffers()
{
	SceneBuffers.Framebuffer.reset();
	SceneBuffers.HitFramebuffer.reset();
	SceneBuffers.PPHitFramebuffer.reset();
	for (int i = 0; i < 2; i++)
	{
		SceneBuffers.PPFramebuffer[i].reset();
		SceneBuffers.PPImage[i].reset();
	}
	SceneBuffers.ColorBuffer.reset();
	SceneBuffers.StagingHitBuffer.reset();
	SceneBuffers.PPHitBuffer.reset();
	SceneBuffers.HitBuffer.reset();
	SceneBuffers.DepthBuffer.reset();
	for (PPBlurLevel& level : SceneBuffers.BlurLevels)
	{
		level.VTexture.reset();
		level.VFramebuffer.reset();
		level.HTexture.reset();
		level.HFramebuffer.reset();
	}
}

GLRenderDevice::ScenePipelineState* GLRenderDevice::GetPipeline(uint32_t PolyFlags, bool tile)
{
	int index;
	if (PolyFlags & PF_Translucent)
	{
		index = 0;
	}
	else if (PolyFlags & PF_Modulated)
	{
		index = 1;
	}
	else if (PolyFlags & PF_Highlighted)
	{
		index = 2;
	}
	else
	{
		index = 3;
	}

	if (PolyFlags & PF_Invisible)
	{
		index |= 4;
	}
	if (PolyFlags & PF_Occlude)
	{
		index |= 8;
	}
	if (PolyFlags & PF_Masked)
	{
		index |= 16;
	}

	if (PolyFlags == PF_SubpixelFont)
	{
		index = 32;
	}

	return tile ? &ScenePass.TilePipelines[index]  :&ScenePass.Pipelines[index];
}

void GLRenderDevice::RunBloomPass()
{
	if (UseES2()) return;
	GLTexture2D* srvs[1] = {};

	float blurAmount = 0.6f + BloomAmount * (1.9f / 255.0f);
	GLBloomPushConstants pushconstants;
	ComputeBlurSamples(7, blurAmount, pushconstants.SampleWeights);

	UploadBloomConstants(pushconstants);

	BindPPStepLayout();
	if (!UseES2() && BloomPass.ConstantBuffer) { GLBuffer* cbs[1] = { BloomPass.ConstantBuffer.get() }; SetUniformBuffers(0, 1, cbs); }
	SetRasterizerState(PresentPass.RasterizerState.get());
	SetDepthStencilState(PresentPass.DepthStencilState.get(), 0);
	SetBlendState(PresentPass.BlendState.get());

	GLViewport viewport = {};
	viewport.MaxDepth = 1.0f;

	// Extract overbright pixels that we want to bloom:
	viewport.Width = (float)SceneBuffers.BlurLevels[0].Width;
	viewport.Height = (float)SceneBuffers.BlurLevels[0].Height;

	srvs[0] = SceneBuffers.PPImage[0].get();
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.BlurLevels[0].VFramebuffer->Handle);
	glDrawBuffer(GL_COLOR_ATTACHMENT0);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glUseProgram(BloomPass.ExtractProgram->Handle);
	SetViewport(viewport);
	SetTextures(0, 1, srvs);
	glDrawArrays(GL_TRIANGLES, 0, 6);

	// Blur and downscale:
	for (int i = 0; i < SceneBuffers.NumBloomLevels - 1; i++)
	{
		auto& blevel = SceneBuffers.BlurLevels[i];
		auto& next = SceneBuffers.BlurLevels[i + 1];

		viewport.Width = (float)blevel.Width;
		viewport.Height = (float)blevel.Height;
		SetViewport(viewport);
		BlurStep(blevel.VTexture.get(), blevel.HFramebuffer.get(), false);
		BlurStep(blevel.HTexture.get(), blevel.VFramebuffer.get(), true);

		// Linear downscale:
		viewport.Width = (float)next.Width;
		viewport.Height = (float)next.Height;
		srvs[0] = blevel.VTexture.get();

		glBindFramebuffer(GL_FRAMEBUFFER, next.VFramebuffer->Handle);
		glDrawBuffer(GL_COLOR_ATTACHMENT0);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glUseProgram(BloomPass.CombineProgram->Handle);
		SetViewport(viewport);
		SetTextures(0, 1, srvs);
		glDrawArrays(GL_TRIANGLES, 0, 6);
	}

	// Blur and upscale:
	for (int i = SceneBuffers.NumBloomLevels - 1; i > 0; i--)
	{
		auto& blevel = SceneBuffers.BlurLevels[i];
		auto& next = SceneBuffers.BlurLevels[i - 1];

		viewport.Width = (float)blevel.Width;
		viewport.Height = (float)blevel.Height;
		SetViewport(viewport);
		BlurStep(blevel.VTexture.get(), blevel.HFramebuffer.get(), false);
		BlurStep(blevel.HTexture.get(), blevel.VFramebuffer.get(), true);

		// Linear upscale:
		viewport.Width = (float)next.Width;
		viewport.Height = (float)next.Height;
		srvs[0] = blevel.VTexture.get();
		glBindFramebuffer(GL_FRAMEBUFFER, next.VFramebuffer->Handle);
		glDrawBuffer(GL_COLOR_ATTACHMENT0);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glUseProgram(BloomPass.CombineProgram->Handle);
		SetViewport(viewport);
		SetTextures(0, 1, srvs);
		glDrawArrays(GL_TRIANGLES, 0, 6);
	}

	viewport.Width = (float)SceneBuffers.BlurLevels[0].Width;
	viewport.Height = (float)SceneBuffers.BlurLevels[0].Height;
	SetViewport(viewport);
	BlurStep(SceneBuffers.BlurLevels[0].VTexture.get(), SceneBuffers.BlurLevels[0].HFramebuffer.get(), false);
	BlurStep(SceneBuffers.BlurLevels[0].HTexture.get(), SceneBuffers.BlurLevels[0].VFramebuffer.get(), true);

	// Add bloom back to scene post process texture:
	viewport.Width = (float)SceneBuffers.Width;
	viewport.Height = (float)SceneBuffers.Height;
	srvs[0] = SceneBuffers.BlurLevels[0].VTexture.get();
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPFramebuffer[0]->Handle);
	glDrawBuffer(GL_COLOR_ATTACHMENT0);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glUseProgram(BloomPass.CombineProgram->Handle);
	SetBlendState(BloomPass.AdditiveBlendState.get());
	SetViewport(viewport);
	SetTextures(0, 1, srvs);
	glDrawArrays(GL_TRIANGLES, 0, 6);
}

void GLRenderDevice::BlurStep(GLTexture2D* input, GLFramebuffer* output, bool vertical)
{
	glBindFramebuffer(GL_FRAMEBUFFER, output->Handle);
	glDrawBuffer(GL_COLOR_ATTACHMENT0);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glUseProgram(vertical ? BloomPass.BlurVerticalProgram->Handle : BloomPass.BlurHorizontalProgram->Handle);
	SetTextures(0, 1, &input);
	glDrawArrays(GL_TRIANGLES, 0, 6);
}

float GLRenderDevice::ComputeBlurGaussian(float n, float theta) // theta = Blur Amount
{
	return (float)((1.0f / std::sqrt(2 * 3.14159265359f * theta)) * std::exp(-(n * n) / (2.0f * theta * theta)));
}

void GLRenderDevice::ComputeBlurSamples(int sampleCount, float blurAmount, float* sampleWeights)
{
	sampleWeights[0] = ComputeBlurGaussian(0, blurAmount);

	float totalWeights = sampleWeights[0];

	for (int i = 0; i < sampleCount / 2; i++)
	{
		float weight = ComputeBlurGaussian(i + 1.0f, blurAmount);

		sampleWeights[i * 2 + 1] = weight;
		sampleWeights[i * 2 + 2] = weight;

		totalWeights += weight * 2;
	}

	for (int i = 0; i < sampleCount; i++)
	{
		sampleWeights[i] /= totalWeights;
	}
}

void GLRenderDevice::CreateBloomPass()
{
	BloomPass.Extract = CreateFragmentShader("BloomPass.Extract", "shaders/BloomExtract.frag");
	BloomPass.ExtractProgram = CreateProgram("BloomPass.ExtractProgram", PresentPass.PPStep, BloomPass.Extract);
	BloomPass.Combine = CreateFragmentShader("BloomPass.Combine", "shaders/BloomCombine.frag");
	BloomPass.CombineProgram = CreateProgram("BloomPass.CombineProgram", PresentPass.PPStep, BloomPass.Combine);
	BloomPass.BlurVertical = CreateFragmentShader("BloomPass.BlurVertical", "shaders/Blur.frag", { "BLUR_VERTICAL" });
	BloomPass.BlurVerticalProgram = CreateProgram("BloomPass.BlurVerticalProgram", PresentPass.PPStep, BloomPass.BlurVertical);
	BloomPass.BlurHorizontal = CreateFragmentShader("BloomPass.BlurHorizontal", "shaders/Blur.frag", { "BLUR_HORIZONTAL" });
	BloomPass.BlurHorizontalProgram = CreateProgram("BloomPass.BlurHorizontalProgram", PresentPass.PPStep, BloomPass.BlurHorizontal);

	if (!UseES2())
		BloomPass.ConstantBuffer = CreateBuffer(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, nullptr, sizeof(GLBloomPushConstants), "BloomPass.ConstantBuffer");
	else if (BloomPass.ExtractProgram && glGetUniformLocation)
	{
		BloomPass.LocSampleWeights = glGetUniformLocation(BloomPass.ExtractProgram->Handle, "SampleWeights0");
	}

	GLBlendDesc blendDesc = {};
	blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
	blendDesc.RenderTarget[0].BlendEnable = true;
	blendDesc.RenderTarget[0].BlendOp = GL_FUNC_ADD;
	blendDesc.RenderTarget[0].BlendOpAlpha = GL_FUNC_ADD;
	blendDesc.RenderTarget[0].SrcBlend = GL_ONE;
	blendDesc.RenderTarget[0].SrcBlendAlpha = GL_ONE;
	blendDesc.RenderTarget[0].DestBlend = GL_ONE;
	blendDesc.RenderTarget[0].DestBlendAlpha = GL_ONE;
	BloomPass.AdditiveBlendState = CreateBlendState(blendDesc);
}

void GLRenderDevice::CreatePresentPass()
{
	std::vector<vec2> positions =
	{
		vec2(-1.0, -1.0),
		vec2( 1.0, -1.0),
		vec2(-1.0,  1.0),
		vec2(-1.0,  1.0),
		vec2( 1.0, -1.0),
		vec2( 1.0,  1.0)
	};

	PresentPass.PPStepVertexBuffer = CreateBuffer(GL_ARRAY_BUFFER, GL_STATIC_DRAW, positions.data(), positions.size() * sizeof(vec2), "PresentPass.PPStepVertexBuffer");
	if (!UseES2())
		PresentPass.PresentConstantBuffer = CreateBuffer(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, nullptr, sizeof(GLPresentPushConstants), "PresentPass.PresentConstantBuffer");

	PresentPass.PPStepLayout = std::make_shared<GLInputLayout>();
	BindPPStepLayout();
	if (PresentPass.PPStepLayout->Handle)
		SetDebugName(PresentPass.PPStepLayout, "PresentPass.PPStepLayout");

	PresentPass.PPStep = CreateVertexShader("PresentPass.PPStep", "shaders/PPStep.vert");

	static const char* transferFunctions[2] = { nullptr, "HDR_MODE" };
	static const char* gammaModes[2] = { "GAMMA_MODE_D3D9", "GAMMA_MODE_XOPENGL" };
	static const char* colorModes[4] = { nullptr, "COLOR_CORRECT_MODE0", "COLOR_CORRECT_MODE1", "COLOR_CORRECT_MODE2" };
	for (int i = 0; i < 16; i++)
	{
		std::vector<std::string> defines;
		if (transferFunctions[i & 1]) defines.push_back(transferFunctions[i & 1]);
		if (gammaModes[(i >> 1) & 1]) defines.push_back(gammaModes[(i >> 1) & 1]);
		if (colorModes[(i >> 2) & 3]) defines.push_back(colorModes[(i >> 2) & 3]);

		PresentPass.Present[i] = CreateFragmentShader("PresentPass.Present", "shaders/Present.frag", defines);
		PresentPass.PresentProgram[i] = CreateProgram("PresentPass.PresentProgram", PresentPass.PPStep, PresentPass.Present[i]);
	}

	// To do: vulkan device didn't have this. Figure out why (maybe we don't need it for OpenGL? can we do like the vulkan device does?
	//PresentPass.HitResolve = CreateFragmentShader("PresentPass.HitResolve", "shaders/HitResolve.frag");
	//PresentPass.HitResolveProgram = CreateProgram("PresentPass.HitResolveProgram", PresentPass.PPStep, PresentPass.HitResolve);

	static const float ditherdata[64] =
	{
		.0078125, .2578125, .1328125, .3828125, .0234375, .2734375, .1484375, .3984375,
		.7578125, .5078125, .8828125, .6328125, .7734375, .5234375, .8984375, .6484375,
		.0703125, .3203125, .1953125, .4453125, .0859375, .3359375, .2109375, .4609375,
		.8203125, .5703125, .9453125, .6953125, .8359375, .5859375, .9609375, .7109375,
		.0390625, .2890625, .1640625, .4140625, .0546875, .3046875, .1796875, .4296875,
		.7890625, .5390625, .9140625, .6640625, .8046875, .5546875, .9296875, .6796875,
		.1015625, .3515625, .2265625, .4765625, .1171875, .3671875, .2421875, .4921875,
		.8515625, .6015625, .9765625, .7265625, .8671875, .6171875, .9921875, .7421875
	};

	PresentPass.DitherTexture = std::make_shared<GLTexture>();
	glBindTexture(GL_TEXTURE_2D, PresentPass.DitherTexture->Handle);
	SetDebugName(PresentPass.DitherTexture, "PresentPass.DitherTexture");
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	if (UseES2())
	{
		uint8_t bytes[64];
		for (int i = 0; i < 64; i++) bytes[i] = (uint8_t)std::lround(ditherdata[i] * 255.0f);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes);
	}
	else
	{
		glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 8, 8, 0, GL_RED, GL_FLOAT, ditherdata);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	(void)glGetError();

	GLBlendDesc blendDesc = {};
	blendDesc.RenderTarget[0].RenderTargetWriteMask = true;
	PresentPass.BlendState = CreateBlendState(blendDesc);

	GLDepthStencilDesc depthStencilDesc = {};
	depthStencilDesc.DepthFunc = GL_ALWAYS;
	PresentPass.DepthStencilState = CreateDepthStencilState(depthStencilDesc);

	GLRasterizerDesc rasterizerDesc = {};
	rasterizerDesc.CullEnable = false;
	PresentPass.RasterizerState = CreateRasterizerState(rasterizerDesc);
}

void GLRenderDevice::Flush(bool AllowPrecache)
{
	DrawBatches();
	ClearTextureCache();

	if (AllowPrecache && UsePrecache)
		PrecacheOnFlip = 1;
}

void GLRenderDevice::MapVertices(bool nextBuffer)
{
	if (nextBuffer)
	{
		GLSceneVertexPos = 0;
		SceneIndexPos = 0;
		Stats.BuffersUsed++;
	}

#ifndef __ANDROID__
	if (!SceneVertices)
	{
		glBindBuffer(GL_ARRAY_BUFFER, ScenePass.VertexBuffer->Handle);
		if (nextBuffer)
			glBufferData(GL_ARRAY_BUFFER, SceneVertexBufferSize * sizeof(GLSceneVertex), nullptr, GL_STREAM_DRAW);
		SceneVertices = (GLSceneVertex*)glMapBufferRange(GL_ARRAY_BUFFER, GLSceneVertexPos * sizeof(GLSceneVertex), (SceneVertexBufferSize - GLSceneVertexPos) * sizeof(GLSceneVertex), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
		SceneVertices -= GLSceneVertexPos;
		if (!SceneVertices && GLSceneVertexPos != 0)
		{
			// Buffer was at end: reset and retry from 0 (defensive).
			GLSceneVertexPos = 0;
			SceneVertices = (GLSceneVertex*)glMapBufferRange(GL_ARRAY_BUFFER, 0, SceneVertexBufferSize * sizeof(GLSceneVertex), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
		}
		if (!SceneVertices)
			throw std::runtime_error("Could not map ScenePass.VertexBuffer");
	}
#else
	// Android/GLES + Mesa: glMapBufferRange with GL_MAP_INVALIDATE_RANGE_BIT
	// on a full buffer or after glBufferData orphaning can return null with
	// GL_INVALID_OPERATION. Use a CPU staging buffer instead: map once,
	// fill on CPU, upload on unmap with glBufferSubData. This is portable
	// and fast enough on mobile (small scene buffers, 16k verts).
	if (!SceneVertices)
	{
		if (!ScenePass.CpuVertexFallback)
		{
			ScenePass.CpuVertexFallback = true;
			// Allocate CPU staging (owned by device, freed never - small)
			ScenePass.CpuVertexData = new GLSceneVertex[SceneVertexBufferSize];
			ScenePass.CpuIndexData = new uint32_t[SceneIndexBufferSize];
		}
		SceneVertices = ScenePass.CpuVertexData;
		// No offset adjustment: CPU pointer starts at 0, positions are tracked separately.
		// ReserveVertices uses SceneVertices + GLSceneVertexPos, which works with base pointer.
		if (!SceneVertices)
			throw std::runtime_error("Could not map ScenePass.VertexBuffer (CPU fallback)");
	}
#endif

	if (!SceneIndexes)
	{
#ifdef __ANDROID__
		if (!SceneIndexes)
		{
			SceneIndexes = ScenePass.CpuIndexData;
			if (!SceneIndexes)
				throw std::runtime_error("Could not map ScenePass.SceneIndexes (CPU fallback)");
		}
#else
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle);
		if (nextBuffer)
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, SceneIndexBufferSize * sizeof(uint32_t), nullptr, GL_STREAM_DRAW);
		SceneIndexes = (uint32_t*)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, SceneIndexPos * sizeof(uint32_t), (SceneIndexBufferSize - SceneIndexPos) * sizeof(uint32_t), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
		SceneIndexes -= SceneIndexPos;
		if (!SceneIndexes && SceneIndexPos != 0)
		{
			SceneIndexPos = 0;
			SceneIndexes = (uint32_t*)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, SceneIndexBufferSize * sizeof(uint32_t), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
		}
		if (!SceneIndexes)
			throw std::runtime_error("Could not map ScenePass.SceneIndexes");
#endif
	}
}

void GLRenderDevice::UnmapVertices()
{
#ifdef __ANDROID__
	// Ensure the scene VAO is active so the EBO bind below lands in the
	// scene VAO (EBO binding is VAO state) and uploads target the right buffer.
	BindSceneLayout();
	// Persistent ring buffer: buffers were allocated once in
	// CreateScenePass. Upload only the used range; never reallocate
	// with glBufferData per flush (that stalls mobile drivers).
	if (SceneVertices && ScenePass.CpuVertexFallback && ScenePass.VertexBuffer)
	{
		if (CachedVBO != ScenePass.VertexBuffer->Handle) { glBindBuffer(GL_ARRAY_BUFFER, ScenePass.VertexBuffer->Handle); CachedVBO = ScenePass.VertexBuffer->Handle; }
		size_t bytes = GLSceneVertexPos * sizeof(GLSceneVertex);
		if (bytes > 0 && glBufferSubData)
			glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, ScenePass.CpuVertexData);
		(void)glGetError();
	}
	SceneVertices = nullptr;
	if (SceneIndexes && ScenePass.CpuVertexFallback && ScenePass.IndexBuffer)
	{
		if (CachedEBO != ScenePass.IndexBuffer->Handle) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle); CachedEBO = ScenePass.IndexBuffer->Handle; }
		size_t bytes = SceneIndexPos * sizeof(uint32_t);
		if (bytes > 0 && glBufferSubData)
			glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, ScenePass.CpuIndexData);
		(void)glGetError();
	}
	SceneIndexes = nullptr;
	(void)SceneVertices; (void)SceneIndexes;
#else
	if (SceneVertices)
	{
		glBindBuffer(GL_ARRAY_BUFFER, ScenePass.VertexBuffer->Handle);
		glUnmapBuffer(GL_ARRAY_BUFFER);
		SceneVertices = nullptr;
		ThrowIfGLError("Could not unmap ScenePass.VertexBuffer");
	}
	if (SceneIndexes)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle);
		glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
		ThrowIfGLError("Could not unmap ScenePass.IndexBuffer");
		SceneIndexes = nullptr;
	}
#endif
}

void GLRenderDevice::Lock(vec4 InFlashScale, vec4 InFlashFog, vec4 ScreenClear, uint8_t* InHitData, int* InHitSize)
{
#ifndef __ANDROID__
	if (Viewport->GetNativePixelWidth() != CurrentSizeX || Viewport->GetNativePixelHeight() != CurrentSizeY)
	{
		if (!SetRes(Viewport->GetNativePixelWidth(), Viewport->GetNativePixelHeight(), CurrentFullscreen))
		{
			Exception::Throw("Could not resize GLRenderDevice");
		}
	}
#else
	// Android: the scene size follows the real landscape surface. The
	// Activity is locked to landscape and configChanges stops Android
	// recreating it, so this only fires at startup and on a real surface
	// resize (new display, fold, resolution change) - never on rotation.
	{
		int sw = Viewport->GetSurfacePixelWidth();
		int sh = Viewport->GetSurfacePixelHeight();
		if (sw > 0 && sh > 0)
		{
			if (sw < sh) { int t = sw; sw = sh; sh = t; }
			if (sw != CurrentSizeX || sh != CurrentSizeY)
			{
				GL_LOG("Lock adopting surface size %d x %d (was %d x %d) line=%d", sw, sh, CurrentSizeX, CurrentSizeY, __LINE__);
				if (!SetRes(sw, sh, true))
					Exception::Throw("Could not resize GLRenderDevice");
			}
		}
	}
#endif

	nulltex = Textures->GetNullTexture();

	int wantedBufferCount = UseVSync ? 2 : 3;
	if (BufferCount != wantedBufferCount)
	{
		BufferCount = wantedBufferCount;
	}

	if (CurrentSizeX && CurrentSizeY)
	{
		try
		{
			ResizeSceneBuffers(CurrentSizeX, CurrentSizeY, GetSettingsMultisample());
		}
		catch (const std::exception& e)
		{
			LogMessage(std::string("Could not resize scene buffers: ") + e.what());
			return;
		}
	}

	HitData = InHitData;
	HitSize = InHitSize;

	FlashScale = InFlashScale;
	FlashFog = InFlashFog;

	float color[4] = { ScreenClear.x, ScreenClear.y, ScreenClear.z, ScreenClear.w };
	float zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.Framebuffer->Handle);
	if (!UseES2() && GLES::Get().MultipleRenderTargets && glDrawBuffers)
	{
		GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
		glDrawBuffers(2, bufs);
	}

	GLViewport viewport = {};
	viewport.Width = (float)CurrentSizeX;
	viewport.Height = (float)CurrentSizeY;
	viewport.MaxDepth = 1.0f;
	SetViewport(viewport);

	glDisable(GL_BLEND);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_STENCIL_TEST);

	glClearColor(color[0], color[1], color[2], color[3]);
#ifdef __ANDROID__
	glClearDepthf(1.0f);
#else
	glClearDepth(1.0f);
#endif
	glClearStencil(0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

	BindSceneLayout();
	if (!UseES2() && ScenePass.ConstantBuffer)
	{
		GLBuffer* cbs[1] = { ScenePass.ConstantBuffer.get() };
		SetUniformBuffers(0, 1, cbs);
	}
	MapVertices(true);

	SceneConstants.HitIndex = 0;
	ForceHitIndex = -1;

	IsLocked = true;
	(void)glGetError();
}

GLPresentPushConstants GLRenderDevice::GetGLPresentPushConstants()
{
	GLPresentPushConstants pushconstants;
	pushconstants.HdrScale = 0.8f + HdrScale * (3.0f / 255.0f);
	if (IsOrtho)
	{
		pushconstants.GammaCorrection = { 1.0f };
		pushconstants.Contrast = 1.0f;
		pushconstants.Saturation = 1.0f;
		pushconstants.Brightness = 0.0f;
	}
	else
	{
		float brightness = clamp(Brightness * 2.0f, 0.05f, 2.99f);

		if (GammaMode == 0)
		{
			float invGammaRed = 1.0f / std::max(brightness + GammaOffset + GammaOffsetRed, 0.001f);
			float invGammaGreen = 1.0f / std::max(brightness + GammaOffset + GammaOffsetGreen, 0.001f);
			float invGammaBlue = 1.0f / std::max(brightness + GammaOffset + GammaOffsetBlue, 0.001f);
			pushconstants.GammaCorrection = vec4(invGammaRed, invGammaGreen, invGammaBlue, 0.0f);
		}
		else
		{
			float invGammaRed = (GammaOffset + GammaOffsetRed + 2.0f) > 0.0f ? 1.0f / (GammaOffset + GammaOffsetRed + 1.0f) : 1.0f;
			float invGammaGreen = (GammaOffset + GammaOffsetGreen + 2.0f) > 0.0f ? 1.0f / (GammaOffset + GammaOffsetGreen + 1.0f) : 1.0f;
			float invGammaBlue = (GammaOffset + GammaOffsetBlue + 2.0f) > 0.0f ? 1.0f / (GammaOffset + GammaOffsetBlue + 1.0f) : 1.0f;
			pushconstants.GammaCorrection = vec4(invGammaRed, invGammaGreen, invGammaBlue, brightness);
		}

		// pushconstants.Contrast = clamp(Contrast, 0.1f, 3.f);
		if (Contrast >= 128)
		{
			pushconstants.Contrast = 1.0f + (Contrast - 128) / 127.0f * 3.0f;
		}
		else
		{
			pushconstants.Contrast = std::max(Contrast / 128.0f, 0.1f);
		}

		// pushconstants.Saturation = clamp(Saturation, -1.0f, 1.0f);
		pushconstants.Saturation = 1.0f - 2.0f * (255 - Saturation) / 255.0f;

		// pushconstants.Brightness = clamp(LinearBrightness, -1.8f, 1.8f);
		if (LinearBrightness >= 128)
		{
			pushconstants.Brightness = (LinearBrightness - 128) / 127.0f * 1.8f;
		}
		else
		{
			pushconstants.Brightness = (128 - LinearBrightness) / 128.0f * -1.8f;
		}
	}
	return pushconstants;
}

void GLRenderDevice::Unlock(bool Blit)
{
	if (!IsLocked) // Don't trust the engine.
		return;

	DrawBatches();
	UnmapVertices();

	(void)glGetError();

	Batch.SceneIndexStart = 0;
	GLSceneVertexPos = 0;
	SceneIndexPos = 0;

	if (Blit)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, SceneBuffers.Framebuffer->Handle);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, SceneBuffers.PPFramebuffer[0]->Handle);
		glDrawBuffer(GL_COLOR_ATTACHMENT0);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		if (glBlitFramebuffer) glBlitFramebuffer(0, 0, SceneBuffers.Width, SceneBuffers.Height, 0, 0, CurrentSizeX, CurrentSizeY, GL_COLOR_BUFFER_BIT, GL_NEAREST); else { glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPFramebuffer[0]->Handle); if (PresentPass.PresentProgram[0]) glUseProgram(PresentPass.PresentProgram[0]->Handle); BindPPStepLayout(); GLTexture* st[1]={SceneBuffers.ColorBuffer.get()}; SetTextures(0,1,st); glDrawArrays(GL_TRIANGLES,0,6); }

		if (Bloom)
		{
			RunBloomPass();
		}

		GLPresentPushConstants pushconstants = GetGLPresentPushConstants();

		// Select present shader based on what the user is actually using
		int presentShader = 0;
		if (ActiveHdr) presentShader |= 1;
		if (GammaMode == 1) presentShader |= 2;
		if (pushconstants.Brightness != 0.0f || pushconstants.Contrast != 1.0f || pushconstants.Saturation != 1.0f) presentShader |= (clamp(GrayFormula, 0, 2) + 1) << 2;

		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glDrawBuffer(GL_BACK);
		glReadBuffer(GL_BACK);
		glUseProgram(PresentPass.PresentProgram[presentShader]->Handle); CachedProgram = PresentPass.PresentProgram[presentShader]->Handle;
		if (UseES2()) { if (PresentPass.LocContrast < 0 && glGetUniformLocation) { GLuint pp=PresentPass.PresentProgram[presentShader]->Handle; PresentPass.LocContrast=glGetUniformLocation(pp,"Contrast"); PresentPass.LocSaturation=glGetUniformLocation(pp,"Saturation"); PresentPass.LocBrightness=glGetUniformLocation(pp,"Brightness"); PresentPass.LocHdrScale=glGetUniformLocation(pp,"HdrScale"); PresentPass.LocGammaCorrection=glGetUniformLocation(pp,"GammaCorrection"); } }

		// On Android the scene buffers already match the real landscape
		// surface, so this present viewport covers the full screen. The
		// scale/center maths below stays as a safety net for any surface
		// that still reports a different size.
		int surfaceWidth = Viewport->GetSurfacePixelWidth();
		int surfaceHeight = Viewport->GetSurfacePixelHeight();
		if (surfaceWidth <= 0) surfaceWidth = CurrentSizeX;
		if (surfaceHeight <= 0) surfaceHeight = CurrentSizeY;
		float surfaceScale = std::min(surfaceWidth / (float)CurrentSizeX, surfaceHeight / (float)CurrentSizeY);
		int presentWidth = std::max(1, (int)std::round(CurrentSizeX * surfaceScale));
		int presentHeight = std::max(1, (int)std::round(CurrentSizeY * surfaceScale));

		// These two viewports belong to the real surface, not to the scene
		// size, so flip them against the surface height directly.
		glDepthRangef(0.0f, 1.0f);
		glViewport(0, 0, surfaceWidth, surfaceHeight);
		glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);

		int presentX = (surfaceWidth - presentWidth) / 2;
		int presentY = (surfaceHeight - presentHeight) / 2;
		glViewport(presentX, surfaceHeight - presentY - presentHeight, presentWidth, presentHeight);

		BindPPStepLayout();

		UploadPresentConstants(pushconstants);

		SetRasterizerState(PresentPass.RasterizerState.get());
		if (!UseES2() && PresentPass.PresentConstantBuffer) { GLBuffer* cbs[1] = { PresentPass.PresentConstantBuffer.get() }; SetUniformBuffers(0, 1, cbs); }
		GLTexture2D* psResources[] = { SceneBuffers.PPImage[0].get(), PresentPass.DitherTexture.get() };
		SetTextures(0, 2, psResources);
		SetDepthStencilState(PresentPass.DepthStencilState.get(), 0);
		SetBlendState(PresentPass.BlendState.get());
		glDrawArrays(GL_TRIANGLES, 0, 6);

		if (Viewport)
		{
			if (UseVSync)
			{
				// Adaptive vsync if available, else plain vsync. Never 2.
				if (!Viewport->SetGLSwapInterval(-1))
					Viewport->SetGLSwapInterval(1);
			}
			else
			{
				// No cap: the present runs at the display rate or faster.
				Viewport->SetGLSwapInterval(0);
			}

			Viewport->SwapGLBuffers();
		}

		Batch.Pipeline = nullptr;
		Batch.Tex = nullptr;
		Batch.Lightmap = nullptr;
		Batch.Detailtex = nullptr;
		Batch.Macrotex = nullptr;
		Batch.SceneIndexStart = 0;

		UpdateLODBias();
	}

	if (HitData)
	{
		// Resolve multisampling
		if (SceneBuffers.Multisample > 1)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPHitFramebuffer->Handle);
			glDrawBuffer(GL_COLOR_ATTACHMENT0);
			glReadBuffer(GL_COLOR_ATTACHMENT0);
			glUseProgram(PresentPass.HitResolveProgram->Handle);

			GLViewport viewport = {};
			viewport.X = (float)HitX;
			viewport.Y = (float)HitY;
			viewport.Width = (float)HitWidth;
			viewport.Height = (float)HitHeight;
			viewport.MaxDepth = 1.0f;
			SetViewport(viewport);

			BindPPStepLayout();
			SetRasterizerState(PresentPass.RasterizerState.get());
			GLTexture2D* srvs[1] = { SceneBuffers.HitBuffer.get() };
			SetTextures(0, 1, srvs);
			SetDepthStencilState(PresentPass.DepthStencilState.get(), 0);
			SetBlendState(PresentPass.BlendState.get());

			glDrawArrays(GL_TRIANGLES, 0, 6);
		}
		else
		{
			glBindFramebuffer(GL_READ_FRAMEBUFFER, SceneBuffers.PPHitFramebuffer->Handle);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, SceneBuffers.HitFramebuffer->Handle);
			glDrawBuffer(GL_COLOR_ATTACHMENT0);
			glReadBuffer(GL_COLOR_ATTACHMENT0);
			if (glBlitFramebuffer) glBlitFramebuffer(HitX, HitY, HitX + HitWidth, HitY + HitHeight, HitX, HitY, HitX + HitWidth, HitY + HitHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}

#if 0
		// Copy the hit buffer to a mappable texture, but only the part we want to examine
		Context->CopySubresourceRegion(SceneBuffers.StagingHitBuffer, 0, 0, 0, 0, SceneBuffers.PPHitBuffer, 0, &box);

		// Lock the buffer and look for the last hit
		int hit = 0;
		GL_MAPPED_SUBRESOURCE mapping = {};
		HRESULT result = Context->Map(SceneBuffers.StagingHitBuffer, 0, GL_MAP_READ, 0, &mapping);
		if (SUCCEEDED(result))
		{
			int width = HitWidth;
			int height = HitHeight;
			for (int y = 0; y < height; y++)
			{
				const int* line = (const int*)(((const char*)mapping.pData) + y * mapping.RowPitch);
				for (int x = 0; x < width; x++)
				{
					hit = std::max(hit, line[x]);
				}
			}
			Context->Unmap(SceneBuffers.StagingHitBuffer, 0);
		}
		hit--;

		hit = std::max(hit, ForceHitIndex);

		if (hit >= 0 && hit < (int)HitQueries.size())
		{
			const HitQuery& query = HitQueries[hit];
			memcpy(HitData, HitBuffer.data() + query.Start, query.Count);
			*HitSize = query.Count;
		}
		else
		{
			*HitSize = 0;
		}
#endif
		if (UseES2() && HitData && SceneBuffers.ColorBuffer && glReadPixels)
		{
			// ES2 hit index was encoded in colour alpha (hit/255). Read back
			// the colour buffer region and recover the max encoded index.
			glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.Framebuffer->Handle);
			int hit = 0;
			if (HitWidth > 0 && HitHeight > 0)
			{
				std::vector<uint8_t> px((size_t)HitWidth * HitHeight * 4);
				glPixelStorei(GL_PACK_ALIGNMENT, 1);
				glReadPixels(HitX, HitY, HitWidth, HitHeight, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
				for (size_t i = 3; i < px.size(); i += 4) hit = std::max(hit, (int)px[i]);
				(void)glGetError();
			}
			hit--;
			hit = std::max(hit, ForceHitIndex);
			if (hit >= 0 && hit < (int)HitQueries.size())
			{
				const HitQuery& q = HitQueries[hit];
				memcpy(HitData, HitBuffer.data() + q.Start, q.Count);
				*HitSize = q.Count;
			}
			else if (HitSize) *HitSize = 0;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDrawBuffer(GL_BACK);
	glReadBuffer(GL_BACK);

	HitQueryStack.clear();
	HitQueries.clear();
	HitBuffer.clear();
	HitData = nullptr;
	HitSize = nullptr;

	IsLocked = false;

	LogFrameStats();
	(void)glGetError();
}

void GLRenderDevice::PushHit(const uint8_t* Data, int Count)
{
	if (Count <= 0) return;
	HitQueryStack.insert(HitQueryStack.end(), Data, Data + Count);

	SetHitLocation();
}

void GLRenderDevice::PopHit(int Count, bool bForce)
{
	if (bForce) // Force hit what we are popping
		ForceHitIndex = (int)(HitQueries.size() - 1);

	HitQueryStack.resize(HitQueryStack.size() - Count);

	SetHitLocation();
}

void GLRenderDevice::SetHitLocation()
{
	DrawBatches();

	if (!HitQueryStack.empty())
	{
		int index = (int)HitQueries.size();

		HitQuery query;
		query.Start = (int)HitBuffer.size();
		query.Count = (int)HitQueryStack.size();
		HitQueries.push_back(query);

		HitBuffer.insert(HitBuffer.end(), HitQueryStack.begin(), HitQueryStack.end());

		SceneConstants.HitIndex = index + 1;
	}
	else
	{
		SceneConstants.HitIndex = 0;
	}

	UploadSceneConstants();
}

void GLRenderDevice::DrawComplexSurface(SurfaceInfo& Surface, SurfaceFacet& Facet)
{
	uint32_t PolyFlags = ApplyPrecedenceRules(Surface.PolyFlags);

	ComplexSurfaceInfo info;
	info.facet = &Facet;
	info.tex = Textures->GetTexture(Surface.Texture, !!(PolyFlags & PF_Masked));
	info.lightmap = Textures->GetTexture(Surface.LightMap, false);
	info.macrotex = Textures->GetTexture(Surface.MacroTexture, false);
	info.detailtex = Textures->GetTexture(Surface.DetailTexture, false);
	info.fogmap = (Surface.FogMap && Surface.FogMap->NumMips > 0 && !Surface.FogMap->Mips[0].Data.empty()) ?
		Textures->GetTexture(Surface.FogMap, false) : nulltex;
	info.editorcolor = nullptr;

	if (Surface.DetailTexture && Surface.FogMap) info.detailtex = nulltex;

	if (info.fogmap != nulltex)
		info.detailtex = info.fogmap;

	SetPipeline(PolyFlags, false);
	SetDescriptorSet(PolyFlags, info);

	DrawComplexSurfaceFaces(info);

	Stats.ComplexSurfaces++;
}

void GLRenderDevice::DrawComplexSurfaceFaces(const ComplexSurfaceInfo& info)
{
	if (info.facet->VertexCount < 3)
		return;

	uint32_t flags = 0;
	if (info.lightmap != nulltex) flags |= 1;
	if (info.macrotex != nulltex) flags |= 2;
	if (info.detailtex != nulltex && info.fogmap == nulltex) flags |= 4;
	if (info.fogmap != nulltex) flags |= 8;
	if (LightMode == 1) flags |= 64;

	vec3 xaxis = info.facet->MapCoords.XAxis;
	vec3 yaxis = info.facet->MapCoords.YAxis;
	float UDot = dot(xaxis, info.facet->MapCoords.Origin);
	float VDot = dot(yaxis, info.facet->MapCoords.Origin);

	float UPan = UDot + info.tex->PanX;
	float VPan = VDot + info.tex->PanY;
	float LMUPan = UDot + info.lightmap->PanX - 0.5f * info.lightmap->UScale;
	float LMVPan = VDot + info.lightmap->PanY - 0.5f * info.lightmap->VScale;
	float MacroUPan = UDot + info.macrotex->PanX;
	float MacroVPan = VDot + info.macrotex->PanY;
	float DetailUPan = UDot + (info.fogmap == nulltex ? info.detailtex->PanX : info.fogmap->PanX - 0.5f * info.fogmap->UScale);
	float DetailVPan = VDot + (info.fogmap == nulltex ? info.detailtex->PanY : info.fogmap->PanY - 0.5f * info.fogmap->VScale);

	float UMult = info.tex->UMult;
	float VMult = info.tex->VMult;
	float LMUMult = info.lightmap->UMult;
	float LMVMult = info.lightmap->VMult;
	float MacroUMult = info.macrotex->UMult;
	float MacroVMult = info.macrotex->VMult;
	float DetailUMult = info.fogmap == nulltex ? info.detailtex->UMult : info.fogmap->UMult;
	float DetailVMult = info.fogmap == nulltex ? info.detailtex->VMult : info.fogmap->VMult;

	vec4 color = info.editorcolor ? *info.editorcolor : vec4(1.0f);

	auto pts = info.facet->Vertices;
	uint32_t vcount = info.facet->VertexCount;

	uint32_t icount = (vcount - 2) * 3;
	auto alloc = ReserveVertices(vcount, icount);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		for (uint32_t i = 0; i < vcount; i++)
		{
			vec3 point = pts[i];
			float u = dot(xaxis, point);
			float v = dot(yaxis, point);

			vptr->Flags = flags;
			vptr->Position.x = point.x;
			vptr->Position.y = point.y;
			vptr->Position.z = point.z;
			vptr->TexCoord.s = (u - UPan) * UMult;
			vptr->TexCoord.t = (v - VPan) * VMult;
			vptr->TexCoord2.s = (u - LMUPan) * LMUMult;
			vptr->TexCoord2.t = (v - LMVPan) * LMVMult;
			vptr->TexCoord3.s = (u - MacroUPan) * MacroUMult;
			vptr->TexCoord3.t = (v - MacroVPan) * MacroVMult;
			vptr->TexCoord4.s = (u - DetailUPan) * DetailUMult;
			vptr->TexCoord4.t = (v - DetailVPan) * DetailVMult;
			vptr->Color = color;
			vptr++;
		}

		for (uint32_t i = vpos + 2; i < vpos + vcount; i++)
		{
			*(iptr++) = vpos;
			*(iptr++) = i - 1;
			*(iptr++) = i;
		}

		UseVertices(vcount, icount);
	}
}

void GLRenderDevice::DrawStencilPolygon(StencilPolygonType type, const vec3* Pts, int NumPts)
{
	if (NumPts < 3) return;

	SetPipeline(&ScenePass.StencilPipelines[(int)type]);
	SetDescriptorSet(0);

	auto alloc = ReserveVertices(NumPts, (NumPts - 2) * 3);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		GLSceneVertex* vertex = vptr;
		for (int i = 0; i < NumPts; i++)
		{
			const vec3* P = Pts + i;
			vertex->Flags = 0;
			vertex->Position.x = P->x;
			vertex->Position.y = P->y;
			vertex->Position.z = P->z;
			vertex->TexCoord.s = 0.0f;
			vertex->TexCoord.t = 0.0f;
			vertex->TexCoord2.s = 0.0f;
			vertex->TexCoord2.t = 0.0f;
			vertex->TexCoord3.s = 0.0f;
			vertex->TexCoord3.t = 0.0f;
			vertex->TexCoord4.s = 0.0f;
			vertex->TexCoord4.t = 0.0f;
			vertex->Color.r = 1.0f;
			vertex->Color.g = 1.0f;
			vertex->Color.b = 1.0f;
			vertex->Color.a = 1.0f;
			vertex++;
		}

		uint32_t vstart = vpos;
		uint32_t vcount = NumPts;
		for (uint32_t i = vstart + 2; i < vstart + vcount; i++)
		{
			*(iptr++) = vstart;
			*(iptr++) = i - 1;
			*(iptr++) = i;
		}

		UseVertices(NumPts, (NumPts - 2) * 3);
	}

	Stats.StencilPolygons++;
}

void GLRenderDevice::DrawGouraudPolygon(TextureInfo& Info, const GouraudVertex* Pts, int NumPts, uint32_t PolyFlags)
{
	if (NumPts < 3) return;

	PolyFlags = ApplyPrecedenceRules(PolyFlags);

	// A mesh/skin with no texture draws the bright purple DEBUGEMPTY fallback.
	GLCachedTexture* tex = Info.Texture ? Textures->GetTexture(&Info, !!(PolyFlags & PF_Masked)) : Textures->GetDebugEmptyTexture();

	SetPipeline(PolyFlags, false);
	SetDescriptorSet(PolyFlags, tex);

	float UMult = tex->UMult;
	float VMult = tex->VMult;

	int flags = (PolyFlags & (PF_RenderFog | PF_Translucent | PF_Modulated)) == PF_RenderFog ? 16 : 0;
	if ((PolyFlags & (PF_Translucent | PF_Modulated)) == 0 && LightMode == 2) flags |= 32;

	auto alloc = ReserveVertices(NumPts, (NumPts - 2) * 3);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		if (PolyFlags & PF_Modulated)
		{
			GLSceneVertex* vertex = vptr;

			for (int i = 0; i < NumPts; i++)
			{
				const GouraudVertex* P = Pts + i;
				vertex->Flags = flags;
				vertex->Position.x = P->Point.x;
				vertex->Position.y = P->Point.y;
				vertex->Position.z = P->Point.z;
				vertex->TexCoord.s = P->UV.x * UMult;
				vertex->TexCoord.t = P->UV.y * VMult;
				vertex->TexCoord2.s = P->Fog.x;
				vertex->TexCoord2.t = P->Fog.y;
				vertex->TexCoord3.s = P->Fog.z;
				vertex->TexCoord3.t = P->Fog.w;
				vertex->TexCoord4.s = 0.0f;
				vertex->TexCoord4.t = 0.0f;
				vertex->Color.r = 1.0f;
				vertex->Color.g = 1.0f;
				vertex->Color.b = 1.0f;
				vertex->Color.a = 1.0f;
				vertex++;
			}
		}
		else
		{
			GLSceneVertex* vertex = vptr;
			for (int i = 0; i < NumPts; i++)
			{
				const GouraudVertex* P = Pts + i;
				vertex->Flags = flags;
				vertex->Position.x = P->Point.x;
				vertex->Position.y = P->Point.y;
				vertex->Position.z = P->Point.z;
				vertex->TexCoord.s = P->UV.x * UMult;
				vertex->TexCoord.t = P->UV.y * VMult;
				vertex->TexCoord2.s = P->Fog.x;
				vertex->TexCoord2.t = P->Fog.y;
				vertex->TexCoord3.s = P->Fog.z;
				vertex->TexCoord3.t = P->Fog.w;
				vertex->TexCoord4.s = 0.0f;
				vertex->TexCoord4.t = 0.0f;
				vertex->Color.r = P->Light.x;
				vertex->Color.g = P->Light.y;
				vertex->Color.b = P->Light.z;
				vertex->Color.a = 1.0f;
				vertex++;
			}
		}

		uint32_t vstart = vpos;
		uint32_t vcount = NumPts;
		for (uint32_t i = vstart + 2; i < vstart + vcount; i++)
		{
			*(iptr++) = vstart;
			*(iptr++) = i - 1;
			*(iptr++) = i;
		}

		UseVertices(NumPts, (NumPts - 2) * 3);
	}

	Stats.GouraudPolygons++;
}

void GLRenderDevice::DrawTile(TextureInfo& Info, float X, float Y, float XL, float YL, float U, float V, float UL, float VL, float Z, vec4 Color, vec4 Fog, uint32_t PolyFlags)
{
	PolyFlags = ApplyPrecedenceRules(PolyFlags);

	if (PolyFlags == PF_SubpixelFont)
	{
		AddDrawBatch();
		Batch.BlendConstants[0] = Color.x;
		Batch.BlendConstants[1] = Color.y;
		Batch.BlendConstants[2] = Color.z;
		Batch.BlendConstants[3] = Color.w;
		Color = vec4(1.0f);
	}

	GLCachedTexture* tex = Textures->GetTexture(&Info, !!(PolyFlags & PF_Masked));
	float UMult = tex->UMult;
	float VMult = tex->VMult;
	float u0 = U * UMult;
	float v0 = V * VMult;
	float u1 = (U + UL) * UMult;
	float v1 = (V + VL) * VMult;
	bool clamp = (u0 >= 0.0f && u1 <= 1.00001f && v0 >= 0.0f && v1 <= 1.00001f);

	SetPipeline(PolyFlags, true);
	SetDescriptorSet(PolyFlags, tex, clamp);

	if (SceneBuffers.Multisample > 1)
	{
		XL = std::floor(X + XL + 0.5f);
		YL = std::floor(Y + YL + 0.5f);
		X = std::floor(X + 0.5f);
		Y = std::floor(Y + 0.5f);
		XL = XL - X;
		YL = YL - Y;
	}

	auto alloc = ReserveVertices(4, 6);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		float r, g, b, a;
		if (PolyFlags & PF_Modulated)
		{
			r = 1.0f;
			g = 1.0f;
			b = 1.0f;
		}
		else
		{
			r = Color.x;
			g = Color.y;
			b = Color.z;
		}
		a = 1.0f;

		float rfx2z = RFX2 * Z;
		float rfy2z = RFY2 * Z;
		X -= CurrentFrame->FX2;
		Y -= CurrentFrame->FY2;
		XL += X;
		YL += Y;
		U *= UMult;
		UL = U + UL * UMult;
		V *= VMult;
		VL = V + VL * VMult;

		vptr[0].Flags = 0;
		vptr[0].Position.x = rfx2z * X;
		vptr[0].Position.y = rfy2z * Y;
		vptr[0].Position.z = Z;
		vptr[0].TexCoord.s = U;
		vptr[0].TexCoord.t = V;
		vptr[0].TexCoord2.s = 0.0f;
		vptr[0].TexCoord2.t = 0.0f;
		vptr[0].TexCoord3.s = 0.0f;
		vptr[0].TexCoord3.t = 0.0f;
		vptr[0].TexCoord4.s = 0.0f;
		vptr[0].TexCoord4.t = 0.0f;
		vptr[0].Color.r = r;
		vptr[0].Color.g = g;
		vptr[0].Color.b = b;
		vptr[0].Color.a = a;

		vptr[1].Flags = 0;
		vptr[1].Position.x = rfx2z * XL;
		vptr[1].Position.y = rfy2z * Y;
		vptr[1].Position.z = Z;
		vptr[1].TexCoord.s = UL;
		vptr[1].TexCoord.t = V;
		vptr[1].TexCoord2.s = 0.0f;
		vptr[1].TexCoord2.t = 0.0f;
		vptr[1].TexCoord3.s = 0.0f;
		vptr[1].TexCoord3.t = 0.0f;
		vptr[1].TexCoord4.s = 0.0f;
		vptr[1].TexCoord4.t = 0.0f;
		vptr[1].Color.r = r;
		vptr[1].Color.g = g;
		vptr[1].Color.b = b;
		vptr[1].Color.a = a;

		vptr[2].Flags = 0;
		vptr[2].Position.x = rfx2z * XL;
		vptr[2].Position.y = rfy2z * YL;
		vptr[2].Position.z = Z;
		vptr[2].TexCoord.s = UL;
		vptr[2].TexCoord.t = VL;
		vptr[2].TexCoord2.s = 0.0f;
		vptr[2].TexCoord2.t = 0.0f;
		vptr[2].TexCoord3.s = 0.0f;
		vptr[2].TexCoord3.t = 0.0f;
		vptr[2].TexCoord4.s = 0.0f;
		vptr[2].TexCoord4.t = 0.0f;
		vptr[2].Color.r = r;
		vptr[2].Color.g = g;
		vptr[2].Color.b = b;
		vptr[2].Color.a = a;

		vptr[3].Flags = 0;
		vptr[3].Position.x = rfx2z * X;
		vptr[3].Position.y = rfy2z * YL;
		vptr[3].Position.z = Z;
		vptr[3].TexCoord.s = U;
		vptr[3].TexCoord.t = VL;
		vptr[3].TexCoord2.s = 0.0f;
		vptr[3].TexCoord2.t = 0.0f;
		vptr[3].TexCoord3.s = 0.0f;
		vptr[3].TexCoord3.t = 0.0f;
		vptr[3].TexCoord4.s = 0.0f;
		vptr[3].TexCoord4.t = 0.0f;
		vptr[3].Color.r = r;
		vptr[3].Color.g = g;
		vptr[3].Color.b = b;
		vptr[3].Color.a = a;

		iptr[0] = vpos;
		iptr[1] = vpos + 1;
		iptr[2] = vpos + 2;
		iptr[3] = vpos;
		iptr[4] = vpos + 2;
		iptr[5] = vpos + 3;

		UseVertices(4, 6);
	}

	Stats.Tiles++;
}

vec4 GLRenderDevice::ApplyInverseGamma(vec4 color)
{
	if (IsOrtho)
		return color;
	float brightness = clamp(Brightness * 2.0f, 0.05f, 2.99f);
	float gammaRed = std::max(brightness + GammaOffset + GammaOffsetRed, 0.001f);
	float gammaGreen = std::max(brightness + GammaOffset + GammaOffsetGreen, 0.001f);
	float gammaBlue = std::max(brightness + GammaOffset + GammaOffsetBlue, 0.001f);
	return vec4(pow(color.r, gammaRed), pow(color.g, gammaGreen), pow(color.b, gammaBlue), color.a);
}

void GLRenderDevice::Draw3DLine(vec4 Color, uint32_t LineFlags, vec3 P1, vec3 P2)
{
	if (IsOrtho)
	{
		auto Frame = CurrentFrame;
		P1.x = (P1.x) / Frame->Zoom + Frame->FX2;
		P1.y = (P1.y) / Frame->Zoom + Frame->FY2;
		P1.z = 1;
		P2.x = (P2.x) / Frame->Zoom + Frame->FX2;
		P2.y = (P2.y) / Frame->Zoom + Frame->FY2;
		P2.z = 1;

		if (std::abs(P2.x - P1.x) + std::abs(P2.y - P1.y) >= 0.2)
		{
			Draw2DLine(Color, LineFlags, P1, P2);
		}
		else if (IsOrthoLowDetail)
		{
			Draw2DPoint(Color, LINE_None, P1.x - 1, P1.y - 1, P1.x + 1, P1.y + 1, P1.z);
		}
	}
	else
	{
		bool occlude = !!(LineFlags & LINE_DepthCued);
		SetPipeline(&ScenePass.LinePipeline[occlude]);
		SetDescriptorSet(PF_Highlighted);
		vec4 color = ApplyInverseGamma(vec4(Color.x, Color.y, Color.z, 1.0f));

		auto alloc = ReserveVertices(2, 2);
		if (alloc.vptr)
		{
			GLSceneVertex* vptr = alloc.vptr;
			uint32_t* iptr = alloc.iptr;
			uint32_t vpos = alloc.vpos;

			vptr[0] = { 0, vec3(P1.x, P1.y, P1.z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };
			vptr[1] = { 0, vec3(P2.x, P2.y, P2.z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };

			iptr[0] = vpos;
			iptr[1] = vpos + 1;

			UseVertices(2, 2);
		}
	}
}

void GLRenderDevice::Draw2DLine(vec4 Color, uint32_t LineFlags, vec3 P1, vec3 P2)
{
	bool occlude = !!(LineFlags & LINE_DepthCued);
	SetPipeline(&ScenePass.LinePipeline[occlude]);
	SetDescriptorSet(PF_Highlighted);
	vec4 color = ApplyInverseGamma(vec4(Color.x, Color.y, Color.z, 1.0f));

	auto alloc = ReserveVertices(2, 2);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		auto Frame = CurrentFrame;
		vptr[0] = { 0, vec3(RFX2 * P1.z * (P1.x - Frame->FX2), RFY2 * P1.z * (P1.y - Frame->FY2), P1.z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };
		vptr[1] = { 0, vec3(RFX2 * P2.z * (P2.x - Frame->FX2), RFY2 * P2.z * (P2.y - Frame->FY2), P2.z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };

		iptr[0] = vpos;
		iptr[1] = vpos + 1;

		UseVertices(2, 2);
	}
}

void GLRenderDevice::Draw2DPoint(vec4 Color, uint32_t LineFlags, float X1, float Y1, float X2, float Y2, float Z)
{
	bool occlude = !!(LineFlags & LINE_DepthCued);
	SetPipeline(&ScenePass.PointPipeline[occlude]);
	SetDescriptorSet(PF_Highlighted);
	vec4 color = ApplyInverseGamma(vec4(Color.x, Color.y, Color.z, 1.0f));

	auto alloc = ReserveVertices(4, 6);
	if (alloc.vptr)
	{
		GLSceneVertex* vptr = alloc.vptr;
		uint32_t* iptr = alloc.iptr;
		uint32_t vpos = alloc.vpos;

		auto Frame = CurrentFrame;
		vptr[0] = { 0, vec3(RFX2 * Z * (X1 - Frame->FX2 - 0.5f), RFY2 * Z * (Y1 - Frame->FY2 - 0.5f), Z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };
		vptr[1] = { 0, vec3(RFX2 * Z * (X2 - Frame->FX2 + 0.5f), RFY2 * Z * (Y1 - Frame->FY2 - 0.5f), Z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };
		vptr[2] = { 0, vec3(RFX2 * Z * (X2 - Frame->FX2 + 0.5f), RFY2 * Z * (Y2 - Frame->FY2 + 0.5f), Z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };
		vptr[3] = { 0, vec3(RFX2 * Z * (X1 - Frame->FX2 - 0.5f), RFY2 * Z * (Y2 - Frame->FY2 + 0.5f), Z), vec2(0.0f), vec2(0.0f), vec2(0.0f), vec2(0.0f), color };

		iptr[0] = vpos;
		iptr[1] = vpos + 1;
		iptr[2] = vpos + 2;
		iptr[3] = vpos;
		iptr[4] = vpos + 2;
		iptr[5] = vpos + 3;

		UseVertices(4, 6);
	}
}

void GLRenderDevice::SetStencilRef(int reference)
{
	if (StencilRef != reference)
	{
		DrawBatches();
		StencilRef = reference;
	}
}

void GLRenderDevice::ClearZ()
{
	DrawBatches();

	glDepthMask(GL_TRUE);
#ifdef __ANDROID__
	glClearDepthf(1.0f);
#else
	glClearDepth(1.0f);
#endif
	glClear(GL_DEPTH_BUFFER_BIT);
}

void GLRenderDevice::ReadPixels(TextureColor* Pixels)
{
	UnmapVertices();

#if 0
	GLTexture2D* stagingTexture = nullptr;

	GL_TEXTURE2D_DESC texDesc = {};
	texDesc.Usage = GL_USAGE_STAGING;
	texDesc.BindFlags = 0;
	texDesc.Width = SceneBuffers.Width;
	texDesc.Height = SceneBuffers.Height;
	texDesc.MipLevels = 1;
	texDesc.ArraySize = 1;
	texDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	texDesc.SampleDesc.Count = 1;
	texDesc.SampleDesc.Quality = 0;
	texDesc.CPUAccessFlags = GL_CPU_ACCESS_READ;
	HRESULT result = Device->CreateTexture2D(&texDesc, nullptr, &stagingTexture);
	if (FAILED(result))
		return;
	SetDebugName(stagingTexture, "ReadPixels.StagingTexture");
#endif
	if (GammaCorrectScreenshots)
	{
		GLPresentPushConstants pushconstants = GetGLPresentPushConstants();

		// Select present shader based on what the user is actually using
		int presentShader = 0;
		if (ActiveHdr) presentShader |= 1;
		if (GammaMode == 1) presentShader |= 2;
		if (pushconstants.Brightness != 0.0f || pushconstants.Contrast != 1.0f || pushconstants.Saturation != 1.0f) presentShader |= (clamp(GrayFormula, 0, 2) + 1) << 2;

		glBindFramebuffer(GL_FRAMEBUFFER, SceneBuffers.PPFramebuffer[1]->Handle);
		glDrawBuffer(GL_COLOR_ATTACHMENT0);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glUseProgram(PresentPass.PresentProgram[presentShader]->Handle); CachedProgram = PresentPass.PresentProgram[presentShader]->Handle;
		if (UseES2()) { if (PresentPass.LocContrast < 0 && glGetUniformLocation) { GLuint pp=PresentPass.PresentProgram[presentShader]->Handle; PresentPass.LocContrast=glGetUniformLocation(pp,"Contrast"); PresentPass.LocSaturation=glGetUniformLocation(pp,"Saturation"); PresentPass.LocBrightness=glGetUniformLocation(pp,"Brightness"); PresentPass.LocHdrScale=glGetUniformLocation(pp,"HdrScale"); PresentPass.LocGammaCorrection=glGetUniformLocation(pp,"GammaCorrection"); } }

		GLViewport viewport = {};
		viewport.Width = (float)CurrentSizeX;
		viewport.Height = (float)CurrentSizeY;
		viewport.MaxDepth = 1.0f;
		SetViewport(viewport);

		BindPPStepLayout();

		UploadPresentConstants(pushconstants);

		GLBuffer* cbs[1] = { PresentPass.PresentConstantBuffer.get() };
		GLTexture2D* psResources[] = { SceneBuffers.PPImage[0].get(), PresentPass.DitherTexture.get() };
		SetRasterizerState(PresentPass.RasterizerState.get());
		SetUniformBuffers(0, 1, cbs);
		SetTextures(0, 2, psResources);
		SetDepthStencilState(PresentPass.DepthStencilState.get(), 0);
		SetBlendState(PresentPass.BlendState.get());
		glDrawArrays(GL_TRIANGLES, 0, 6);

#if 0
		Context->CopyResource(stagingTexture, SceneBuffers.PPImage[1]);
#endif
	}
	else
	{
#if 0
		Context->CopyResource(stagingTexture, SceneBuffers.PPImage[0]);
#endif
	}

#if 0
	GL_MAPPED_SUBRESOURCE mapped = {};
	result = Context->Map(stagingTexture, 0, GL_MAP_READ, 0, &mapped);
	if (SUCCEEDED(result))
	{
		uint8_t* srcpixels = (uint8_t*)mapped.pData;
		int w = CurrentSizeX;
		int h = CurrentSizeY;
		void* data = Pixels;

		for (int y = 0; y < h; y++)
		{
			int desty = GammaCorrectScreenshots ? y : (h - y - 1);
			uint8_t* dest = (uint8_t*)data + desty * w * 4;
			uint16_t* src = (uint16_t*)(srcpixels + y * mapped.RowPitch);
			for (int x = 0; x < w; x++)
			{
				float red = halfToFloatSimple(*(src++));
				float green = halfToFloatSimple(*(src++));
				float blue = halfToFloatSimple(*(src++));
				float alpha = halfToFloatSimple(*(src++));

				dest[0] = (int)clamp(std::round(blue * 255.0f), 0.0f, 255.0f);
				dest[1] = (int)clamp(std::round(green * 255.0f), 0.0f, 255.0f);
				dest[2] = (int)clamp(std::round(red * 255.0f), 0.0f, 255.0f);
				dest[3] = (int)clamp(std::round(alpha * 255.0f), 0.0f, 255.0f);
				dest += 4;
			}
		}

		Context->Unmap(stagingTexture, 0);
	}

	stagingTexture->Release();
#endif

	if (IsLocked)
		MapVertices(false);
}

void GLRenderDevice::EndFlash()
{
	if (FlashScale != vec4(0.5f, 0.5f, 0.5f, 0.0f) || FlashFog != vec4(0.0f, 0.0f, 0.0f, 0.0f))
	{
		DrawBatches();

		vec4 color(FlashFog.x, FlashFog.y, FlashFog.z, 1.0f - std::min(FlashScale.x * 2.0f, 1.0f));
		vec2 zero2(0.0f);

		SceneConstants.ObjectToProjection = mat4::identity();
		SceneConstants.ObjectToView = mat4::identity();
		SceneConstants.NearClip = vec4(0.0f, 0.0f, 0.0f, 0.0f);
		SceneConstants.PortalClip = vec4(0.0f, 0.0f, 0.0f, 0.0f);

		UploadSceneConstants();

		SetPipeline(PF_Highlighted, true);
		SetDescriptorSet(0);

		auto alloc = ReserveVertices(4, 6);
		if (alloc.vptr)
		{
			GLSceneVertex* vptr = alloc.vptr;
			uint32_t* iptr = alloc.iptr;
			uint32_t vpos = alloc.vpos;

			vptr[0] = { 0, vec3(-1.0f, -1.0f, 0.0f), zero2, zero2, zero2, zero2, color };
			vptr[1] = { 0, vec3(1.0f, -1.0f, 0.0f), zero2, zero2, zero2, zero2, color };
			vptr[2] = { 0, vec3(1.0f,  1.0f, 0.0f), zero2, zero2, zero2, zero2, color };
			vptr[3] = { 0, vec3(-1.0f,  1.0f, 0.0f), zero2, zero2, zero2, zero2, color };

			iptr[0] = vpos;
			iptr[1] = vpos + 1;
			iptr[2] = vpos + 2;
			iptr[3] = vpos;
			iptr[4] = vpos + 2;
			iptr[5] = vpos + 3;

			UseVertices(4, 6);
		}

		DrawBatches();
		if (CurrentFrame)
			SetSceneNode(CurrentFrame);
	}
}

void GLRenderDevice::SetSceneNode(SceneNode* Frame)
{
	DrawBatches();

	CurrentFrame = Frame;
	Aspect = Frame->FY / Frame->FX;
	RProjZ = (float)std::tan(radians(Frame->FovAngle) * 0.5);
	RFX2 = 2.0f * RProjZ / Frame->FX;
	RFY2 = 2.0f * RProjZ * Aspect / Frame->FY;

	SceneViewport = {};
	SceneViewport.X = (float)Frame->XB;
	SceneViewport.Y = (float)(SceneBuffers.Height - Frame->YB - Frame->Y);
	SceneViewport.Width = (float)Frame->X;
	SceneViewport.Height = (float)Frame->Y;
	SceneViewport.MinDepth = 0.1f;
	SceneViewport.MaxDepth = 1.0f;
	SetViewport(SceneViewport);

	SceneConstants.ObjectToProjection = mat4::frustum(-RProjZ, RProjZ, -Aspect * RProjZ, Aspect * RProjZ, 1.0f, 32768.0f, handedness::left, clipzrange::negative_positive_w);

	// TBD; do this or do like UE1 does and do the transform on the CPU?
	// maybe optionally do one or the other? transform on CPU can be super slow --Xaleros
	SceneConstants.ObjectToProjection = SceneConstants.ObjectToProjection * Frame->WorldToView * Frame->ObjectToWorld;

	SceneConstants.ObjectToView = Frame->WorldToView * Frame->ObjectToWorld;
	SceneConstants.NearClip = Frame->NearClip;
	SceneConstants.PortalClip = Frame->PortalClip;

	UploadSceneConstants();
}

void GLRenderDevice::SetBufferData(GLenum target, GLenum usage, GLBuffer* buffer, const void* data, size_t size)
{
	glBindBuffer(target, buffer->Handle);
	glBufferData(target, size, data, usage);
}

void GLRenderDevice::SetBlendState(GLBlendState* blendState, const float* blendConstants)
{
#ifdef __ANDROID__
	// GLES 3.1 supports independent blend via glBlendFuncSeparatei etc.,
	// but Mesa on the emulator rejects index 1 with INVALID_VALUE when
	// only one draw buffer is active in some paths. Use the non-indexed
	// path on Android: the scene FBO has two attachments but hit buffer
	// blending is disabled anyway (see CreateScenePass).
	if (false && blendState->desc.IndependentBlendEnable)
#else
	if (blendState->desc.IndependentBlendEnable)
#endif
	{
		// To do: this might require OpenGL 4.0 - glBlendFuncSeparatei does, not sure about glEnablei(GL_BLEND)
		for (int i = 0; i < 2; i++)
		{
			const GLBlendDesc::Target& target = blendState->desc.RenderTarget[i];
			GLboolean maskValue = target.RenderTargetWriteMask ? GL_TRUE : GL_FALSE;
			glColorMaski(i, maskValue, maskValue, maskValue, maskValue);
			if (target.BlendEnable)
			{
				glEnablei(GL_BLEND, i);
				glBlendEquationSeparatei(i, target.BlendOp, target.BlendOpAlpha);
				glBlendFuncSeparatei(i, target.SrcBlend, target.DestBlend, target.SrcBlendAlpha, target.DestBlendAlpha);
			}
			else
			{
				glDisablei(GL_BLEND, i);
			}
		}
	}
	else
	{
		const GLBlendDesc::Target& target = blendState->desc.RenderTarget[0];
		GLboolean maskValue = target.RenderTargetWriteMask ? GL_TRUE : GL_FALSE;
		glColorMask(maskValue, maskValue, maskValue, maskValue);
		if (target.BlendEnable)
		{
			glEnable(GL_BLEND);
			glBlendEquationSeparate(target.BlendOp, target.BlendOpAlpha);
			glBlendFuncSeparate(target.SrcBlend, target.DestBlend, target.SrcBlendAlpha, target.DestBlendAlpha);
		}
		else
		{
			glDisable(GL_BLEND);
		}
	}

	if (blendConstants)
		glBlendColor(blendConstants[0], blendConstants[1], blendConstants[2], blendConstants[3]);
}

void GLRenderDevice::SetDepthStencilState(GLDepthStencilState* depthStencilState, int stencilRef)
{
	if (depthStencilState->desc.DepthEnable)
		glEnable(GL_DEPTH_TEST);
	else
		glDisable(GL_DEPTH_TEST);

	glDepthFunc(depthStencilState->desc.DepthFunc);
	glDepthMask(depthStencilState->desc.DepthWriteMask ? GL_TRUE : GL_FALSE);

	if (depthStencilState->desc.StencilEnable)
	{
		glEnable(GL_STENCIL_TEST);
		glStencilFunc(depthStencilState->desc.StencilFunc, stencilRef, depthStencilState->desc.StencilMask);
		glStencilOp(depthStencilState->desc.StencilFailOp, depthStencilState->desc.StencilDepthFailOp, depthStencilState->desc.StencilPassOp);
	}
	else
	{
		glDisable(GL_STENCIL_TEST);
	}
}

void GLRenderDevice::SetRasterizerState(GLRasterizerState* rasterizerState)
{
	if (rasterizerState->desc.CullEnable)
		glEnable(GL_CULL_FACE);
	else
		glDisable(GL_CULL_FACE);

	glFrontFace(rasterizerState->desc.FrontCounterClockwise ? GL_CCW : GL_CW);

#ifndef __ANDROID__
	if (rasterizerState->desc.DepthClipEnable)
		glEnable(GL_DEPTH_CLAMP);
	else
		glDisable(GL_DEPTH_CLAMP);
#else
	// GL_DEPTH_CLAMP is not available in GLES 3.1. Skip it.
#endif

#ifdef __ANDROID__
	// GLES: GL_MULTISAMPLE is not an enable token; multisampling is
	// always on for MSAA framebuffers and off otherwise.
	(void)rasterizerState->desc.MultisampleEnable;
#else
	if (rasterizerState->desc.MultisampleEnable)
		glEnable(GL_MULTISAMPLE);
	else
		glDisable(GL_MULTISAMPLE);
#endif

	if (rasterizerState->desc.DepthBias != 0)
	{
		glEnable(GL_POLYGON_OFFSET_FILL);
		glPolygonOffset(rasterizerState->desc.SlopeScaledDepthBias, (GLfloat)rasterizerState->desc.DepthBias);
	}
	else
	{
		glDisable(GL_POLYGON_OFFSET_FILL);
	}
}

void GLRenderDevice::SetUniformBuffers(int start, int count, GLBuffer** buffers)
{
	if (UseES2()) return; // plain uniforms are uploaded by Upload*Constants
	for (int i = 0; i < count; i++)
	{
		GLuint h = buffers[i] ? buffers[i]->Handle : 0;
		int slot = start + i < 2 ? start + i : 1;
		if (CachedUBOs[slot] == h) continue;
		CachedUBOs[slot] = h;
		glBindBufferBase(GL_UNIFORM_BUFFER, start + i, h);
	}
}

void GLRenderDevice::SetTextures(int start, int count, GLTexture** textures)
{
	// Texture uploads and render target setup call glBindTexture directly, so
	// a unit cache can point at a handle that is no longer bound and then
	// skip the needed bind. Always bind: four bind calls per draw batch are
	// cheap and the sampled textures are always correct.
	glActiveTexture(GL_TEXTURE0 + start);
	for (int i = 0; i < count; i++)
	{
		int unit = start + i;
		GLuint h = textures[i] ? textures[i]->Handle : 0;
		glActiveTexture(GL_TEXTURE0 + unit);
		glBindTexture(GL_TEXTURE_2D, h);
		if (unit >= 0 && unit < 4) CachedBoundData[unit] = h;
	}
	glActiveTexture(GL_TEXTURE0);
}

void GLRenderDevice::SetSamplers(int start, int count, GLSampler** samplers)
{
	const GLES::Capabilities& caps = GLES::Get();
	if (!caps.SamplerObjects)
		return; // ES2: ApplySamplerState (DrawEntry) sets texture params
	for (int i = 0; i < count; i++)
	{
		glBindSampler(start + i, samplers[i] ? samplers[i]->Handle : 0);
	}
}


void GLRenderDevice::ResetGLStateCache()
{
	CachedProgram = 0;
	for (auto& h : CachedBoundData) h = 0xFFFFFFFFu;
	CachedVBO = 0; CachedEBO = 0; CachedVAO = 0xFFFFFFFFu;
	CachedBlendState = nullptr; CachedDepthStencilState = nullptr; CachedStencilRef = -1;
	CachedRasterizerState = nullptr;
	CachedUBOs[0] = CachedUBOs[1] = 0;
}

void GLRenderDevice::LogFrameStats()
{
	FrameCounter++;
	FramesSinceFpsLog++;
	if (!LogMilestones) { if ((FrameCounter % 600) == 0) GL_LOG("frame %llu draws=%d uploads=%d line=%d", (unsigned long long)FrameCounter, Stats.DrawCalls, Stats.Uploads, __LINE__); return; }
	int64_t nowms = (int64_t)(clock() * 1000 / CLOCKS_PER_SEC);
	if (LastFpsLogMs == 0) { LastFpsLogMs = nowms; return; }
	int64_t dt = nowms - LastFpsLogMs;
	if (dt >= 2000)
	{
		double fps = dt > 0 ? (double)FramesSinceFpsLog * 1000.0 / (double)dt : 0.0;
		GL_LOG("FPS %.1f frames=%llu draws=%d uploads=%d es2=%d line=%d", fps,
			(unsigned long long)FrameCounter, Stats.DrawCalls, Stats.Uploads, UseES2() ? 1 : 0, __LINE__);
		LastFpsLogMs = nowms; FramesSinceFpsLog = 0;
		Stats.DrawCalls = 0; Stats.Uploads = 0;
	}
}

void GLRenderDevice::BindSceneLayout()
{
	if (!ScenePass.VertexBuffer) return;
	const GLES::Capabilities& caps = GLES::Get();
	if (caps.VertexArrays && ScenePass.InputLayout && ScenePass.InputLayout->Handle)
	{
		if (CachedVAO != ScenePass.InputLayout->Handle)
		{
			glBindVertexArray(ScenePass.InputLayout->Handle);
			CachedVAO = ScenePass.InputLayout->Handle;
			// GLInputLayout ctor only gen'd the VAO (attribs were never
			// recorded), so define them now, exactly once per VAO bind.
			if (!ScenePass.AttribsRecorded)
			{
				ScenePass.AttribsRecorded = true;
				if (ScenePass.VertexBuffer) glBindBuffer(GL_ARRAY_BUFFER, ScenePass.VertexBuffer->Handle);
				if (ScenePass.IndexBuffer) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle);
				glEnableVertexAttribArray(0);
				if (UseES2() || !glVertexAttribIPointer)
					glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Flags));
				else
					glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Flags));
				glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Position));
				glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord));
				glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord2));
				glEnableVertexAttribArray(4); glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord3));
				glEnableVertexAttribArray(5); glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord4));
				glEnableVertexAttribArray(6); glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Color));
			}
		}
		if (CachedEBO != ScenePass.IndexBuffer->Handle)
		{
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle);
			CachedEBO = ScenePass.IndexBuffer->Handle;
		}
		return;
	}
	// ES 2.0 / no VAO: rebind attribute pointers every draw (cheap, 7 attribs).
	if (CachedVAO != 0)
	{
		if (caps.VertexArrays && glBindVertexArray)
			glBindVertexArray(0);
		CachedVAO = 0;
	}
	if (CachedVBO != ScenePass.VertexBuffer->Handle)
	{
		glBindBuffer(GL_ARRAY_BUFFER, ScenePass.VertexBuffer->Handle);
		CachedVBO = ScenePass.VertexBuffer->Handle;
	}
	if (CachedEBO != ScenePass.IndexBuffer->Handle)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ScenePass.IndexBuffer->Handle);
		CachedEBO = ScenePass.IndexBuffer->Handle;
	}
	if (UseES2())
	{
		// aFlagsF is a float attribute carrying the small integer flags.
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Flags));
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Position));
		glEnableVertexAttribArray(2);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord));
		glEnableVertexAttribArray(3);
		glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord2));
		glEnableVertexAttribArray(4);
		glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord3));
		glEnableVertexAttribArray(5);
		glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord4));
		glEnableVertexAttribArray(6);
		glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Color));
	}
	else
	{
		glEnableVertexAttribArray(0);
		glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Flags));
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Position));
		glEnableVertexAttribArray(2);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord));
		glEnableVertexAttribArray(3);
		glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord2));
		glEnableVertexAttribArray(4);
		glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord3));
		glEnableVertexAttribArray(5);
		glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, TexCoord4));
		glEnableVertexAttribArray(6);
		glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(GLSceneVertex), (const void*)offsetof(GLSceneVertex, Color));
	}
}

void GLRenderDevice::BindPPStepLayout()
{
	if (!PresentPass.PPStepVertexBuffer) return;
	const GLES::Capabilities& caps = GLES::Get();
	if (caps.VertexArrays && PresentPass.PPStepLayout && PresentPass.PPStepLayout->Handle)
	{
		if (CachedVAO != PresentPass.PPStepLayout->Handle)
		{
			glBindVertexArray(PresentPass.PPStepLayout->Handle);
			CachedVAO = PresentPass.PPStepLayout->Handle;
			glBindBuffer(GL_ARRAY_BUFFER, PresentPass.PPStepVertexBuffer->Handle);
			CachedVBO = PresentPass.PPStepVertexBuffer->Handle;
			glEnableVertexAttribArray(0);
			glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(vec2), (const void*)offsetof(vec2, x));
		}
		return;
	}
	if (CachedVAO != 0) {
		if (caps.VertexArrays && glBindVertexArray)
			glBindVertexArray(0);
		CachedVAO = 0;
	}
	if (CachedVBO != PresentPass.PPStepVertexBuffer->Handle)
	{
		glBindBuffer(GL_ARRAY_BUFFER, PresentPass.PPStepVertexBuffer->Handle);
		CachedVBO = PresentPass.PPStepVertexBuffer->Handle;
	}
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(vec2), (const void*)offsetof(vec2, x));
}

void GLRenderDevice::UploadSceneConstants()
{
	if (UseES2())
	{
		if (ScenePass.LocObjectToProjection >= 0 && glUniformMatrix4fv)
			glUniformMatrix4fv(ScenePass.LocObjectToProjection, 1, GL_FALSE, SceneConstants.ObjectToProjection.matrix);
		if (ScenePass.LocObjectToView >= 0 && glUniformMatrix4fv)
			glUniformMatrix4fv(ScenePass.LocObjectToView, 1, GL_FALSE, SceneConstants.ObjectToView.matrix);
		if (ScenePass.LocNearClip >= 0 && glUniform4f)
			glUniform4f(ScenePass.LocNearClip, SceneConstants.NearClip.x, SceneConstants.NearClip.y, SceneConstants.NearClip.z, SceneConstants.NearClip.w);
		if (ScenePass.LocPortalClip >= 0 && glUniform4f)
			glUniform4f(ScenePass.LocPortalClip, SceneConstants.PortalClip.x, SceneConstants.PortalClip.y, SceneConstants.PortalClip.z, SceneConstants.PortalClip.w);
		if (ScenePass.LocHitIndex >= 0 && glUniform1f)
		{
			float h = SceneConstants.HitIndex > 255 ? 255.0f : (float)SceneConstants.HitIndex;
			glUniform1f(ScenePass.LocHitIndex, h);
		}
	}
	else if (ScenePass.ConstantBuffer)
	{
		SetBufferData(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, ScenePass.ConstantBuffer.get(), &SceneConstants, sizeof(GLScenePushConstants));
	}
}

void GLRenderDevice::UploadPresentConstants(const GLPresentPushConstants& pc)
{
	if (UseES2())
	{
		if (PresentPass.LocContrast >= 0 && glUniform1f) glUniform1f(PresentPass.LocContrast, pc.Contrast);
		if (PresentPass.LocSaturation >= 0 && glUniform1f) glUniform1f(PresentPass.LocSaturation, pc.Saturation);
		if (PresentPass.LocBrightness >= 0 && glUniform1f) glUniform1f(PresentPass.LocBrightness, pc.Brightness);
		if (PresentPass.LocHdrScale >= 0 && glUniform1f) glUniform1f(PresentPass.LocHdrScale, pc.HdrScale);
		if (PresentPass.LocGammaCorrection >= 0 && glUniform4f) glUniform4f(PresentPass.LocGammaCorrection, pc.GammaCorrection.x, pc.GammaCorrection.y, pc.GammaCorrection.z, pc.GammaCorrection.w);
	}
	else if (PresentPass.PresentConstantBuffer)
	{
		SetBufferData(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, PresentPass.PresentConstantBuffer.get(), &pc, sizeof(GLPresentPushConstants));
	}
}

void GLRenderDevice::UploadBloomConstants(const GLBloomPushConstants& pc)
{
	if (UseES2())
	{
		if (BloomPass.LocSampleWeights >= 0 && glUniform1fv)
			glUniform1fv(BloomPass.LocSampleWeights, 7, pc.SampleWeights);
	}
	else if (BloomPass.ConstantBuffer)
	{
		SetBufferData(GL_UNIFORM_BUFFER, GL_STREAM_DRAW, BloomPass.ConstantBuffer.get(), &pc, sizeof(GLBloomPushConstants));
	}
}

void GLRenderDevice::ApplySamplerState(int unit, int mode, GLTexture* texture)
{
	if (mode < 0 || mode > 15) return;
	const SamplerModeParam& pm = SamplerModeParams[mode];
	GLint wrap = pm.Wrap;
	if (wrap == GL_MIRROR_CLAMP_TO_EDGE) wrap = GL_CLAMP_TO_EDGE;
	if (!GLES::Get().NPOTRepeat && wrap != GL_CLAMP_TO_EDGE) wrap = GL_CLAMP_TO_EDGE;
	if (!GLES::Get().NPOTRepeat && texture)
	{
		// NPOT clamp is decided per texture in upload manager; cached texture
		// flag is not visible here, so clamp on ES2 for repeat modes only
		// when texture is NPOT-sized is handled by texture params below.
		(void)texture;
	}
	GLint minFilter = pm.MinFilter;
	GLint magFilter = pm.MagFilter;
	// A mipmap min filter on a texture with only one level makes the texture
	// incomplete on ES 2.0 (it samples black). Pick the base filter instead.
	int mipLevels = texture ? texture->MipLevels : 1;
	if (mipLevels <= 1)
	{
		minFilter = (magFilter == GL_NEAREST) ? GL_NEAREST : GL_LINEAR;
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
	if (!UseES2())
	{
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MIN_LOD, pm.MinLod);
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, pm.MinLod + LODBias);
	}
	if (pm.Anisotropy > 1.0f && GLES::Get().Anisotropy && glTexParameterf)
		glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, pm.Anisotropy);
	(void)unit;
}

std::shared_ptr<GLTexture> GLRenderDevice::CreateRenderTargetTexture(GLenum internalformat, GLenum format, GLenum type)
{
	auto tex = std::make_shared<GLTexture>();
	glBindTexture(GL_TEXTURE_2D, tex->Handle);
	glTexImage2D(GL_TEXTURE_2D, 0, internalformat, SceneBuffers.Width, SceneBuffers.Height, 0, format, type, nullptr);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	return tex;
}

void GLRenderDevice::SetViewport(const GLViewport& viewport)
{
	glViewport((GLint)std::round(viewport.X), (GLint)std::round(CurrentSizeY - viewport.Y - viewport.Height), (GLsizei)std::round(viewport.Width), (GLsizei)std::round(viewport.Height));
#ifdef __ANDROID__
	glDepthRangef((GLfloat)viewport.MinDepth, (GLfloat)viewport.MaxDepth);
#else
	glDepthRange((GLdouble)viewport.MinDepth, (GLdouble)viewport.MaxDepth);
#endif
}

void GLRenderDevice::PrecacheTexture(TextureInfo& Info, uint32_t PolyFlags)
{
	PolyFlags = ApplyPrecedenceRules(PolyFlags);
	Textures->GetTexture(&Info, !!(PolyFlags & PF_Masked));
}

void GLRenderDevice::ClearTextureCache()
{
	Textures->ClearCache();
}

bool GLRenderDevice::SupportsTextureFormat(TextureFormat Format)
{
	return Uploads->SupportsTextureFormat(Format);
}

void GLRenderDevice::UpdateTextureRect(TextureInfo& Info, int U, int V, int UL, int VL)
{
	Textures->UpdateTextureRect(&Info, U, V, UL, VL);
}

void GLRenderDevice::AddDrawBatch()
{
	if (Batch.SceneIndexStart != SceneIndexPos)
	{
		Batch.SceneIndexEnd = SceneIndexPos;
		QueuedBatches.push_back(Batch);
		Batch.SceneIndexStart = SceneIndexPos;
	}
}

void GLRenderDevice::DrawBatches(bool nextBuffer)
{
	AddDrawBatch();

	ThrowIfGLError("DrawBatches failed (before draw)");

	UnmapVertices();

	for (const DrawBatchEntry& entry : QueuedBatches)
		DrawEntry(entry);
	QueuedBatches.clear();

	ThrowIfGLError("DrawBatches failed (after draw)");

	MapVertices(nextBuffer);

	Batch.SceneIndexStart = SceneIndexPos;
}

void GLRenderDevice::DrawEntry(const DrawBatchEntry& entry)
{
	size_t icount = entry.SceneIndexEnd - entry.SceneIndexStart;

	GLTexture2D* views[4] =
	{
		entry.Tex->Texture.get(),
		entry.Lightmap->Texture.get(),
		entry.Macrotex->Texture.get(),
		entry.Detailtex->Texture.get()
	};

	GLSampler* samplers[4] =
	{
		ScenePass.Samplers[entry.TexSamplerMode].get(),
		ScenePass.Samplers[0].get(),
		ScenePass.Samplers[entry.MacrotexSamplerMode].get(),
		ScenePass.Samplers[entry.DetailtexSamplerMode].get()
	};

	if (SceneViewport.MinDepth != entry.Pipeline->MinDepth || SceneViewport.MaxDepth != entry.Pipeline->MaxDepth)
	{
		SceneViewport.MinDepth = entry.Pipeline->MinDepth;
		SceneViewport.MaxDepth = entry.Pipeline->MaxDepth;
		SetViewport(SceneViewport);
	}

	{
		GLuint ph = entry.Pipeline->ShaderProgram ? entry.Pipeline->ShaderProgram->Handle : 0;
		if (ph != CachedProgram) { glUseProgram(ph); CachedProgram = ph; if (UseES2()) UploadSceneConstants(); }
	}
	SetSamplers(0, 4, samplers);
	SetTextures(0, 4, views);
	if (UseES2()) { int modes[4]={(int)entry.TexSamplerMode,0,(int)entry.MacrotexSamplerMode,(int)entry.DetailtexSamplerMode}; for(int u=0;u<4;u++){ glActiveTexture(GL_TEXTURE0+u); ApplySamplerState(u, modes[u], views[u]); } glActiveTexture(GL_TEXTURE0); }
	SetBlendState(entry.Pipeline->BlendState.get(), entry.BlendConstants);
	SetDepthStencilState(entry.Pipeline->DepthStencilState.get(), StencilRef);
	SetRasterizerState(entry.Pipeline->RasterizerState[SceneBuffers.Multisample > 1]);

	glDrawElements(entry.Pipeline->PrimitiveTopology, (GLsizei)icount, GL_UNSIGNED_INT, (void*)(entry.SceneIndexStart * sizeof(uint32_t)));
	Stats.DrawCalls++;
}

void GLRenderDevice::SetDebugName(GLenum type, GLuint handle, const char* name)
{
	// Note: only exists in OpenGL 4.3 or if GL_KHR_debug extension is reported
	if (UseDebugLayer && glObjectLabel)
	{
		// OpenGL sucks!
		GLint maxlength = 0;
		glGetIntegerv(GL_MAX_LABEL_LENGTH, &maxlength);
		glObjectLabel(type, handle, (GLsizei)std::min((GLint)strlen(name), maxlength), name);
	}
}

std::shared_ptr<GLBlendState> GLRenderDevice::CreateBlendState(const GLBlendDesc& desc)
{
	return std::make_shared<GLBlendState>(desc);
}

std::shared_ptr<GLRasterizerState> GLRenderDevice::CreateRasterizerState(const GLRasterizerDesc& desc)
{
	return std::make_shared<GLRasterizerState>(desc);
}

std::shared_ptr<GLDepthStencilState> GLRenderDevice::CreateDepthStencilState(const GLDepthStencilDesc& desc)
{
	return std::make_shared<GLDepthStencilState>(desc);
}

std::shared_ptr<GLBuffer> GLRenderDevice::CreateBuffer(GLenum target, GLenum usage, const void* data, size_t size, const char* debugName)
{
	auto buffer = std::make_shared<GLBuffer>();
	glBindBuffer(target, buffer->Handle);
	SetDebugName(buffer, debugName);
	glBufferData(target, size, data, usage);
	ThrowIfGLError((std::string("CreateBuffer failed for ") + debugName).c_str());
	return buffer;
}

std::shared_ptr<GLProgram> GLRenderDevice::CreateProgram(const std::string& programName, std::shared_ptr<GLVertexShader> vertexShader, std::shared_ptr<GLFragmentShader> fragmentShader)
{
	auto program = std::make_shared<GLProgram>();
	SetDebugName(program, programName.c_str());
	glAttachShader(program->Handle, vertexShader->Handle);
	glAttachShader(program->Handle, fragmentShader->Handle);
#ifdef __ANDROID__
	if (UseES2() && glBindAttribLocation)
	{
		glBindAttribLocation(program->Handle, 0, "aFlagsF");
		glBindAttribLocation(program->Handle, 1, "aPosition");
		glBindAttribLocation(program->Handle, 2, "aTexCoord");
		glBindAttribLocation(program->Handle, 3, "aTexCoord2");
		glBindAttribLocation(program->Handle, 4, "aTexCoord3");
		glBindAttribLocation(program->Handle, 5, "aTexCoord4");
		glBindAttribLocation(program->Handle, 6, "aColor");
		glBindAttribLocation(program->Handle, 0, "aPos");
	}
#endif
	glLinkProgram(program->Handle);
	GLint status = GL_FALSE;
	glGetProgramiv(program->Handle, GL_LINK_STATUS, &status);
	if (status == GL_FALSE)
	{
		GLint length = 0;
		glGetProgramiv(program->Handle, GL_INFO_LOG_LENGTH, &length);
		std::string log;
		log.resize(length);
		glGetProgramInfoLog(program->Handle, length, &length, log.data());
		log.resize(length);
		throw std::runtime_error("Could not link program'" + programName + "':" + log);
	}

	// GLSL ES 3.00 cannot bind a texture unit in the shader, so assign the
	// unit of every sampler here. This matches SetTextures(start, count) with
	// the scene samplers at 0-3 and the post process ones at 0-1.
	static const struct { const char* Name; int Unit; } SamplerUnits[] =
	{
		{ "tex", 0 }, { "lightmap", 1 }, { "macro", 2 }, { "detail", 3 },
		{ "texSampler", 0 }, { "texDither", 1 }
	};
	glUseProgram(program->Handle);
	for (const auto& unit : SamplerUnits)
	{
		GLint location = glGetUniformLocation(program->Handle, unit.Name);
		if (location != -1)
			glUniform1i(location, unit.Unit);
	}
	return program;
}

std::shared_ptr<GLVertexShader> GLRenderDevice::CreateVertexShader(const std::string& shaderName, const std::string& filename, const std::vector<std::string> defines)
{
	auto shader = std::make_shared<GLVertexShader>();
	SetDebugName(shader, shaderName.c_str());
	CompileGlsl(shader.get(), filename, defines);
	return shader;
}

std::shared_ptr<GLFragmentShader> GLRenderDevice::CreateFragmentShader(const std::string& shaderName, const std::string& filename, const std::vector<std::string> defines)
{
	auto shader = std::make_shared<GLFragmentShader>();
	SetDebugName(shader, shaderName.c_str());
	CompileGlsl(shader.get(), filename, defines);
	return shader;
}

void GLRenderDevice::CompileGlsl(GLShader* shader, const std::string& filename, const std::vector<std::string> defines)
{
#ifdef __ANDROID__
	std::string code;
	if (UseES2())
		code = "#version 100\r\nprecision highp float;\r\nprecision highp int;\r\n#define GLES2 1\r\n";
	else
		code = "#version 300 es\r\nprecision highp float;\r\nprecision highp int;\r\n";
#else
	std::string code = "#version 420\r\n";
#endif
	for (const std::string& define : defines)
	{
		code += "#define ";
		code += define;
		code += "\r\n";
	}
	code += "#line 1\r\n";
	code += GLFileResource::readAllText(filename);

	GLchar* source = (GLchar*)code.data();
	GLint length = (GLint)code.size();
	glShaderSource(shader->Handle, 1, &source, &length);
	glCompileShader(shader->Handle);

	GLint status = GL_FALSE;
	glGetShaderiv(shader->Handle, GL_COMPILE_STATUS, &status);
	if (status == GL_FALSE)
	{
		GLint length = 0;
		glGetShaderiv(shader->Handle, GL_INFO_LOG_LENGTH, &length);
		std::string log;
		log.resize(length);
		glGetShaderInfoLog(shader->Handle, length, &length, log.data());
		log.resize(length);
		throw std::runtime_error("Could not compile shader '" + filename + "':" + log);
	}
}
