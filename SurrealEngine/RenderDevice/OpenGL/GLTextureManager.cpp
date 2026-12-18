
#include "Precomp.h"
#include "GLTextureManager.h"
#include "GLRenderDevice.h"
#include "GLESCapabilities.h"
#include "GLCachedTexture.h"

GLTextureManager::GLTextureManager(GLRenderDevice* renderer) : renderer(renderer)
{
}

GLTextureManager::~GLTextureManager()
{
	ClearCache();
}

GLCachedTexture* GLTextureManager::GetFromCache(int masked, uint64_t cacheID)
{
	if (LastTextureResult[masked].first == cacheID && LastTextureResult[masked].second)
		return LastTextureResult[masked].second;

	LastTextureResult[masked].first = cacheID;
	LastTextureResult[masked].second = TextureCache[masked][cacheID].get();

	return LastTextureResult[masked].second;
}

void GLTextureManager::UpdateTextureRect(TextureInfo* info, int x, int y, int w, int h)
{
	GLCachedTexture* tex = GetFromCache(0, info->CacheID);
	if (tex)
	{
		renderer->Uploads->UploadTextureRect(tex, *info, x, y, w, h);
		info->bRealtimeChanged = 0;
	}
}

GLCachedTexture* GLTextureManager::GetTexture(TextureInfo* info, bool masked)
{
	if (!info)
		return GetNullTexture();

	if (info->Texture && (info->Texture->PolyFlags() & PF_Masked))
		masked = true;

	if (info->Format != TextureFormat::P8)
		masked = false;

	GLCachedTexture* tex = GetFromCache((int)masked, info->CacheID);
	if (!tex)
	{
		std::unique_ptr<GLCachedTexture>& tex2 = TextureCache[(int)masked][info->CacheID];
		tex2.reset(new GLCachedTexture());
		tex = tex2.get();

		renderer->Uploads->UploadTexture(tex, *info, masked);
	}
	else
	{
		if (info->bRealtimeChanged)
			UploadTexture(info, masked, tex);
	}

	float uscale = info->UScale;
	float vscale = info->VScale;
	tex->UScale = uscale;
	tex->VScale = vscale;
	tex->PanX = info->Pan.x;
	tex->PanY = info->Pan.y;
	tex->UMult = 1.0f / (uscale * info->USize);
	tex->VMult = 1.0f / (vscale * info->VSize);

	return tex;
}

void GLTextureManager::UploadTexture(TextureInfo* info, bool masked, GLCachedTexture* tex)
{
	if (info->bRealtimeChanged)
	{
		info->bRealtimeChanged = 0;
		renderer->Uploads->UploadTexture(tex, *info, masked);
	}
}

void GLTextureManager::ClearCache()
{
	for (auto& cache : TextureCache)
	{
		cache.clear();
	}
	for (auto& texture : LastTextureResult)
		texture = {};
}

GLCachedTexture* GLTextureManager::CreateNullTexture()
{
	NullTexture.reset(new GLCachedTexture());
	uint32_t white = 0xffffffff;
	NullTexture->Texture = std::make_shared<GLTexture2D>();
	glBindTexture(GL_TEXTURE_2D, NullTexture->Texture->Handle);
	// No sized format on ES 2.0: upload unsized GL_RGBA.
	glTexImage2D(GL_TEXTURE_2D, 0, GLES::Get().Major >= 3 ? GL_RGBA8 : GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	return NullTexture.get();
}

GLCachedTexture* GLTextureManager::CreateDebugEmptyTexture()
{
	DebugEmptyTexture.reset(new GLCachedTexture());
	// RGBA bytes: R=255, G=0, B=255, A=255 -> bright purple DEBUGEMPTY.
	uint32_t purple = 0xffff00ff;
	DebugEmptyTexture->Texture = std::make_shared<GLTexture2D>();
	glBindTexture(GL_TEXTURE_2D, DebugEmptyTexture->Texture->Handle);
	glTexImage2D(GL_TEXTURE_2D, 0, GLES::Get().Major >= 3 ? GL_RGBA8 : GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &purple);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	DebugEmptyTexture->UScale = 1.0f;
	DebugEmptyTexture->VScale = 1.0f;
	DebugEmptyTexture->UMult = 1.0f;
	DebugEmptyTexture->VMult = 1.0f;
	return DebugEmptyTexture.get();
}
