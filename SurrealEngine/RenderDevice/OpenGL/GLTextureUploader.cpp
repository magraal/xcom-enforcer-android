
#include "Precomp.h"
#include "GLTextureUploader.h"
#include "GLESCapabilities.h"
#include "Packages/Engine/Resources/Textures/UTexture.h"
#include "RenderDevice/RenderDevice.h"
#include <map>

#ifdef USE_SSE2
#include <immintrin.h>
#endif

GLTextureUploader* GLTextureUploader::GetUploader(TextureFormat format)
{
	static std::map<TextureFormat, std::unique_ptr<GLTextureUploader>> Uploaders;
	if (Uploaders.empty())
	{
		const GLES::Capabilities& caps = GLES::Get();
		Uploaders[TextureFormat::P8].reset(new GLTextureUploader_P8());
		Uploaders[TextureFormat::BGRA8_LM].reset(new GLTextureUploader_BGRA8_LM());
		Uploaders[TextureFormat::R5G6B5].reset(new GLTextureUploader_Simple(GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 2));
		// S3TC is a desktop extension most phones lack. Always CPU decode
		// BC1/2/3 to RGBA so every phone accepts the upload.
		Uploaders[TextureFormat::BC1].reset(new GLTextureUploader_BC(8, false));
		Uploaders[TextureFormat::BC2].reset(new GLTextureUploader_BC(16, false));
		Uploaders[TextureFormat::BC3].reset(new GLTextureUploader_BC(16, true));
		Uploaders[TextureFormat::BC1_PA].reset(new GLTextureUploader_BC(8, false));
		Uploaders[TextureFormat::RGB8].reset(new GLTextureUploader_RGB8());
		if (caps.BGRAUpload)
			Uploaders[TextureFormat::BGRA8].reset(new GLTextureUploader_Simple(GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE, 4));
		else
			Uploaders[TextureFormat::BGRA8].reset(new GLTextureUploader_BGRA8());
		Uploaders[TextureFormat::RGBA32_F].reset(new GLTextureUploader_Simple(GL_RGBA32F, GL_RGBA, GL_FLOAT, 16));
	}

	auto it = Uploaders.find(format);
	if (it != Uploaders.end())
		return it->second.get();
	else
		return nullptr;
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_P8::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 4;
}

void GLTextureUploader_P8::UploadRect(void* d, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width;
	uint8_t* src = mip->Data.data() + x + y * pitch;
	TextureColor* Ptr = (TextureColor*)d;
	if (masked)
	{
		TextureColor translucent(0, 0, 0, 0);
		for (int i = 0; i < h; i++)
		{
			for (int j = 0; j < w; j++)
			{
				int idx = src[j];
				*Ptr++ = (idx != 0) ? palette[idx] : translucent;
			}
			src += pitch;
		}
	}
	else
	{
		for (int i = 0; i < h; i++)
		{
			for (int j = 0; j < w; j++)
			{
				int idx = src[j];
				*Ptr++ = palette[idx];
			}
			src += pitch;
		}
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_RGB8::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 4;
}

void GLTextureUploader_RGB8::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width * 3;
	uint8_t* src = ((uint8_t*)mip->Data.data()) + x + y * pitch;
	auto Ptr = (TextureColor*)dst;
	for (int i = 0; i < h; i++)
	{
		int k = 0;
		for (int j = 0; j < w; j++)
		{
			Ptr->R = src[k++];
			Ptr->G = src[k++];
			Ptr->B = src[k++];
			Ptr->A = 255;
			Ptr++;
		}
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_BGRA8::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 4;
}

void GLTextureUploader_BGRA8::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width;
	TextureColor* src = ((TextureColor*)mip->Data.data()) + x + y * pitch;
	auto Ptr = (TextureColor*)dst;
	for (int i = 0; i < h; i++)
	{
		for (int j = 0; j < w; j++)
		{
			TextureColor Src = src[j];
			Ptr->R = Src.B;
			Ptr->G = Src.G;
			Ptr->B = Src.R;
			Ptr->A = Src.A;
			Ptr++;
		}
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_BGRA8_LM::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 4;
}

void GLTextureUploader_BGRA8_LM::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
#ifdef USE_SSE2
	int pitch = mip->Width;
	TextureColor* src = ((TextureColor*)mip->Data.data()) + x + y * pitch;
	auto Ptr = (TextureColor*)dst;
	if (w % 4 == 0)
	{
		for (int i = 0; i < h; i++)
		{
			for (int j = 0; j < w; j += 4)
			{
				__m128i p = _mm_loadu_si128((const __m128i*)(src + j));
				__m128i p_hi = _mm_unpackhi_epi8(p, _mm_setzero_si128());
				__m128i p_lo = _mm_unpacklo_epi8(p, _mm_setzero_si128());
				p_hi = _mm_shufflehi_epi16(p_hi, _MM_SHUFFLE(3, 0, 1, 2));
				p_hi = _mm_shufflelo_epi16(p_hi, _MM_SHUFFLE(3, 0, 1, 2));
				p_hi = _mm_slli_epi16(p_hi, 1);
				p_lo = _mm_shufflehi_epi16(p_lo, _MM_SHUFFLE(3, 0, 1, 2));
				p_lo = _mm_shufflelo_epi16(p_lo, _MM_SHUFFLE(3, 0, 1, 2));
				p_lo = _mm_slli_epi16(p_lo, 1);
				p = _mm_packus_epi16(p_lo, p_hi);
				_mm_storeu_si128((__m128i*)(Ptr + j), p);
			}
			Ptr += w;
			src += pitch;
		}
	}
	else
	{
		for (int i = 0; i < h; i++)
		{
			for (int j = 0; j < w; j++)
			{
				TextureColor Src = src[j];
				Ptr->R = Src.B << 1;
				Ptr->G = Src.G << 1;
				Ptr->B = Src.R << 1;
				Ptr->A = Src.A << 1;
				Ptr++;
			}
			src += pitch;
		}
	}
#else
	int pitch = mip->Width;
	TextureColor* src = ((TextureColor*)mip->Data.data()) + x + y * pitch;
	auto Ptr = (TextureColor*)dst;
	for (int i = 0; i < h; i++)
	{
		for (int j = 0; j < w; j++)
		{
			TextureColor Src = src[j];
			Ptr->R = Src.B << 1;
			Ptr->G = Src.G << 1;
			Ptr->B = Src.R << 1;
			Ptr->A = Src.A << 1;
			Ptr++;
		}
		src += pitch;
	}
#endif
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_RGB10A2::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 8;
}

void GLTextureUploader_RGB10A2::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width;
	uint32_t* src = ((uint32_t*)mip->Data.data()) + x + y * pitch;
	uint16_t* Ptr = (uint16_t*)dst;
	for (int i = 0; i < h; i++)
	{
		for (int j = 0; j < w; j++)
		{
			uint32_t c = *Ptr;
			uint32_t r = (c >> 22) & 0x3ff;
			uint32_t g = (c >> 12) & 0x3ff;
			uint32_t b = (c >> 2) & 0x3ff;
			uint32_t a = c & 0x3;

			r = r * 0xffff / 0x3ff;
			g = g * 0xffff / 0x3ff;
			b = b * 0xffff / 0x3ff;
			a = a * 0xffff / 0x3;

			*(Ptr++) = r;
			*(Ptr++) = g;
			*(Ptr++) = b;
			*(Ptr++) = a;
		}
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_RGB10A2_UI::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 8;
}

void GLTextureUploader_RGB10A2_UI::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width;
	uint32_t* src = ((uint32_t*)mip->Data.data()) + x + y * pitch;
	uint16_t* Ptr = (uint16_t*)dst;
	for (int i = 0; i < h; i++)
	{
		for (int j = 0; j < w; j++)
		{
			uint32_t c = *Ptr;
			uint32_t r = (c >> 22) & 0x3ff;
			uint32_t g = (c >> 12) & 0x3ff;
			uint32_t b = (c >> 2) & 0x3ff;
			uint32_t a = c & 0x3;

			*(Ptr++) = r;
			*(Ptr++) = g;
			*(Ptr++) = b;
			*(Ptr++) = a;
		}
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_RGB10A2_LM::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 8;
}

void GLTextureUploader_RGB10A2_LM::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width;
	uint32_t* src = ((uint32_t*)mip->Data.data()) + x + y * pitch;
	uint16_t* Ptr = (uint16_t*)dst;
	for (int i = 0; i < h; i++)
	{
		for (int j = 0; j < w; j++)
		{
			uint32_t c = *Ptr;
			uint32_t r = (c >> 22) & 0x3ff;
			uint32_t g = (c >> 12) & 0x3ff;
			uint32_t b = (c >> 2) & 0x3ff;
			uint32_t a = c & 0x3;

			r = (r << 1) * 0xffff / 0xff;
			g = (g << 1) * 0xffff / 0xff;
			b = (b << 1) * 0xffff / 0xff;
			a = (a << 1) * 0xffff / 0x3;

			*(Ptr++) = r;
			*(Ptr++) = g;
			*(Ptr++) = b;
			*(Ptr++) = a;
		}
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_Simple::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * BytesPerPixel;
}

void GLTextureUploader_Simple::UploadRect(void* d, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int pitch = mip->Width * BytesPerPixel;
	int size = w * BytesPerPixel;
	uint8_t* src = mip->Data.data() + x * BytesPerPixel + y * pitch;
	uint8_t* dst = (uint8_t*)d;
	for (int i = 0; i < h; i++)
	{
		memcpy(dst, src, size);
		dst += size;
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_4x4Block::GetUploadSize(int x, int y, int w, int h)
{
	int x0 = x / 4;
	int y0 = y / 4;
	int x1 = (x + w + 3) / 4;
	int y1 = (y + h + 3) / 4;
	return (x1 - x0) * (y1 - y0) * BytesPerBlock;
}

void GLTextureUploader_4x4Block::UploadRect(void* d, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int x0 = x / 4;
	int y0 = y / 4;
	int x1 = (x + w + 3) / 4;
	int y1 = (y + h + 3) / 4;

	int pitch = (mip->Width + 3) / 4 * BytesPerBlock;
	int size = (x1 - x0) * BytesPerBlock;
	uint8_t* src = mip->Data.data() + x0 * BytesPerBlock + y0 * pitch;
	uint8_t* dst = (uint8_t*)d;
	for (int i = y0; i < y1; i++)
	{
		memcpy(dst, src, size);
		dst += size;
		src += pitch;
	}
}


/////////////////////////////////////////////////////////////////////////////

int GLTextureUploader_2DBlock::GetUploadSize(int x, int y, int w, int h)
{
	int x0 = x / BlockX;
	int y0 = y / BlockY;
	int x1 = (x + w + BlockX - 1) / BlockX;
	int y1 = (y + h + BlockY - 1) / BlockY;
	return (x1 - x0) * (y1 - y0) * BytesPerBlock;
}

void GLTextureUploader_2DBlock::UploadRect(void* d, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	int x0 = x / BlockX;
	int y0 = y / BlockY;
	int x1 = (x + w + BlockX - 1) / BlockX;
	int y1 = (y + h + BlockY - 1) / BlockY;

	int pitch = (mip->Width + BlockX - 1) / BlockX * BytesPerBlock;
	int size = (x1 - x0) * BytesPerBlock;
	uint8_t* src = mip->Data.data() + x0 * BytesPerBlock + y0 * pitch;
	uint8_t* dst = (uint8_t*)d;
	for (int i = y0; i < y1; i++)
	{
		memcpy(dst, src, size);
		dst += size;
		src += pitch;
	}
}

/////////////////////////////////////////////////////////////////////////////

namespace BCDecode
{
	inline uint32_t Read32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
	inline uint16_t Read16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }

	inline void Expand565(uint16_t c, uint8_t& r, uint8_t& g, uint8_t& b)
	{
		r = (uint8_t)(((c >> 11) & 31) * 255 / 31);
		g = (uint8_t)(((c >> 5) & 31) * 255 / 31);
		b = (uint8_t)((c & 31) * 255 / 31);
	}

	// One DXT1 colour block: 8 bytes (endpoint0, endpoint1, 32 x 2-bit).
	inline void DecodeColorBlock(const uint8_t* block, TextureColor* out, bool withAlpha)
	{
		uint8_t r0, g0, b0, r1, g1, b1;
		Expand565(Read16(block), r0, g0, b0);
		Expand565(Read16(block + 2), r1, g1, b1);
		uint32_t indices = Read32(block + 4);
		uint8_t sr[4], sg[4], sb[4], sa[4];
		sr[0] = r0; sg[0] = g0; sb[0] = b0; sa[0] = 255;
		sr[1] = r1; sg[1] = g1; sb[1] = b1; sa[1] = 255;
		if (r0 > r1 || !withAlpha)
		{
			sr[2] = (uint8_t)((r0 * 2 + r1) / 3); sg[2] = (uint8_t)((g0 * 2 + g1) / 3); sb[2] = (uint8_t)((b0 * 2 + b1) / 3); sa[2] = 255;
			sr[3] = (uint8_t)((r0 + r1 * 2) / 3); sg[3] = (uint8_t)((g0 + g1 * 2) / 3); sb[3] = (uint8_t)((b0 + b1 * 2) / 3); sa[3] = 255;
		}
		else
		{
			sr[2] = (uint8_t)((r0 + r1) / 2); sg[2] = (uint8_t)((g0 + g1) / 2); sb[2] = (uint8_t)((b0 + b1) / 2); sa[2] = 255;
			sr[3] = 0; sg[3] = 0; sb[3] = 0; sa[3] = 0;
		}
		for (int i = 0; i < 16; i++)
		{
			int idx = (indices >> (i * 2)) & 3;
			out[i].R = sr[idx]; out[i].G = sg[idx]; out[i].B = sb[idx]; out[i].A = sa[idx];
		}
	}

	// One 4x4 alpha block (BC2: 4-bit explicit, BC3: interpolated 3-bit).
	inline void DecodeAlphaBlock(const uint8_t* block, TextureColor* out, bool interpolated)
	{
		if (!interpolated)
		{
			for (int i = 0; i < 16; i++)
			{
				uint8_t byte = block[i / 2];
				out[i].A = (uint8_t)(((i & 1) ? (byte >> 4) : (byte & 15)) * 17);
			}
		}
		else
		{
			uint8_t a0 = block[0], a1 = block[1];
			uint8_t table[8];
			table[0] = a0; table[1] = a1;
			if (a0 > a1)
				for (int k = 0; k < 6; k++) table[2 + k] = (uint8_t)(((6 - k) * a0 + (k + 1) * a1) / 7);
			else
			{
				for (int k = 0; k < 4; k++) table[2 + k] = (uint8_t)(((4 - k) * a0 + (k + 1) * a1) / 5);
				table[6] = 0; table[7] = 255;
			}
			uint64_t bits = 0;
			for (int k = 0; k < 6; k++) bits |= (uint64_t)block[2 + k] << (k * 8);
			for (int i = 0; i < 16; i++) out[i].A = table[(bits >> (i * 3)) & 7];
		}
	}
}

int GLTextureUploader_BC::GetUploadSize(int x, int y, int w, int h)
{
	return w * h * 4;
}

void GLTextureUploader_BC::UploadRect(void* dst, UnrealMipmap* mip, int x, int y, int w, int h, TextureColor* palette, bool masked)
{
	TextureColor* Ptr = (TextureColor*)dst;
	int srcPitchBlocks = (mip->Width + 3) / 4;
	int bw = ((w + 3) / 4) * 4;
	int bh = ((h + 3) / 4) * 4;
	TextureColor block[16];
	for (int by = 0; by < bh; by += 4)
	{
		for (int bx = 0; bx < bw; bx += 4)
		{
			int sx = x + bx, sy = y + by;
			const uint8_t* srcBlock = mip->Data.data() + ((sy / 4) * srcPitchBlocks + sx / 4) * BlockBytes;
			if (BlockBytes == 8)
			{
				BCDecode::DecodeColorBlock(srcBlock, block, true);
			}
			else
			{
				BCDecode::DecodeAlphaBlock(srcBlock, block, InterpAlpha);
				BCDecode::DecodeColorBlock(srcBlock + 8, block, false);
			}
			for (int row = 0; row < 4; row++)
			{
				int py = by + row;
				if (py < 0 || py >= h) continue;
				for (int col = 0; col < 4; col++)
				{
					int px = bx + col;
					if (px < 0 || px >= w) continue;
					TextureColor c = block[row * 4 + col];
					if (masked && c.A < 128) c.A = 0;
					Ptr[py * w + px] = c;
				}
			}
		}
	}
}
