#pragma once

#include <unordered_map>

struct TextureInfo;
class GLRenderDevice;
class GLCachedTexture;

class GLTextureManager
{
public:
	GLTextureManager(GLRenderDevice* renderer);
	~GLTextureManager();

	void UpdateTextureRect(TextureInfo* info, int x, int y, int w, int h);
	GLCachedTexture* GetTexture(TextureInfo* info, bool masked);

	void ClearCache();
	int GetTexturesInCache() { return (int)(TextureCache[0].size() + TextureCache[1].size()); }

	GLCachedTexture* GetNullTexture()
	{
		if (NullTexture)
			return NullTexture.get();
		return CreateNullTexture();
	}

	// Bright purple placeholder for a missing mesh or skin texture.
	GLCachedTexture* GetDebugEmptyTexture()
	{
		if (DebugEmptyTexture)
			return DebugEmptyTexture.get();
		return CreateDebugEmptyTexture();
	}

private:
	void UploadTexture(TextureInfo* info, bool masked, GLCachedTexture* tex);
	GLCachedTexture* CreateNullTexture();
	GLCachedTexture* CreateDebugEmptyTexture();

	GLCachedTexture* GetFromCache(int masked, uint64_t cacheID);

	GLRenderDevice* renderer = nullptr;
	std::unordered_map<uint64_t, std::unique_ptr<GLCachedTexture>> TextureCache[2];
	std::unique_ptr<GLCachedTexture> NullTexture;
	std::unique_ptr<GLCachedTexture> DebugEmptyTexture;

	std::pair<uint64_t, GLCachedTexture*> LastTextureResult[2];
};
