#include "surrealwidgets/core/resourcedata.h"
#include <fstream>
#include <stdexcept>
#include <vector>
#include <string>
#include <memory>

// Android has no GTK and no fontconfig. The system fonts are well known files
// in /system/fonts.

static std::vector<uint8_t> ReadAllBytes(const std::string& filename)
{
	std::ifstream file(filename, std::ios::binary | std::ios::ate);
	if (!file)
		throw std::runtime_error("Could not open: " + filename);

	std::streamsize size = file.tellg();
	file.seekg(0, std::ios::beg);

	std::vector<uint8_t> buffer(size);
	if (!file.read(reinterpret_cast<char*>(buffer.data()), size))
		throw std::runtime_error("Could not read: " + filename);

	return buffer;
}

static std::vector<SingleFontData> LoadSystemFontFile(const std::vector<std::string>& candidates)
{
	for (const std::string& filename : candidates)
	{
		try
		{
			SingleFontData fontdata;
			fontdata.fontdata = ReadAllBytes(filename);
			return { std::move(fontdata) };
		}
		catch (...)
		{
		}
	}
	throw std::runtime_error("Could not find a system font");
}

std::vector<SingleFontData> ResourceData::LoadSystemFont()
{
	return LoadSystemFontFile({
		"/system/fonts/Roboto-Regular.ttf",
		"/system/fonts/DroidSans.ttf",
		"/system/fonts/NotoSans-Regular.ttf"
	});
}

std::vector<SingleFontData> ResourceData::LoadMonospaceSystemFont()
{
	return LoadSystemFontFile({
		"/system/fonts/DroidSansMono.ttf",
		"/system/fonts/RobotoMono-Regular.ttf",
		"/system/fonts/NotoSansMono-Regular.ttf"
	});
}

double ResourceData::GetSystemFontSize()
{
	return 16.0;
}

class ResourceLoaderAndroid : public ResourceLoader
{
public:
	std::vector<SingleFontData> LoadFont(const std::string& name) override
	{
		if (name == "system")
			return ResourceData::LoadSystemFont();
		else if (name == "monospace")
			return ResourceData::LoadMonospaceSystemFont();
		else
			return { SingleFontData{ReadAllBytes(name + ".ttf"), ""} };
	}

	std::vector<uint8_t> ReadAllBytes(const std::string& filename) override
	{
		return ::ReadAllBytes(filename);
	}
};

struct ResourceDefaultLoader
{
	ResourceDefaultLoader() { loader = std::make_unique<ResourceLoaderAndroid>(); }
	std::unique_ptr<ResourceLoader> loader;
};

static std::unique_ptr<ResourceLoader>& GetLoader()
{
	static ResourceDefaultLoader loader;
	return loader.loader;
}

ResourceLoader* ResourceLoader::Get()
{
	return GetLoader().get();
}

void ResourceLoader::Set(std::unique_ptr<ResourceLoader> instance)
{
	GetLoader() = std::move(instance);
}
