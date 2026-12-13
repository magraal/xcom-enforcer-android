
#include "Precomp.h"
#include "WidgetResourceData.h"
#include "Utils/File.h"
#include <miniz.h>
#include "Utils/Exception.h"
#include <cstdlib>
#include <cctype>
#include <string>
#include <surrealwidgets/core/theme.h>
#include <surrealwidgets/window/window.h>

class ResourceLoaderPK3 : public ResourceLoader
{
public:
	ResourceLoaderPK3()
	{
		// On Android the Java side unpacks the PK3 from the APK assets into
		// the app files folder, which it also sets as HOME. Look there first.
		// The other paths are the desktop locations from before.
		std::vector<std::string> candidates;
		if (const char* home = std::getenv("HOME"))
		{
			candidates.push_back((fs::path(home) / "SurrealEngine.pk3").string());
		}
		candidates.push_back((fs::path{ OS::executable_path() } / "SurrealEngine.pk3").string());
#ifndef WIN32
		candidates.push_back("/usr/share/surrealengine/SurrealEngine.pk3");
		if (const char* home = std::getenv("HOME"))
		{
			std::string directory = (fs::path(home) / ".local/share/surrealengine").string();
			if (const char* xdg_data_home = std::getenv("XDG_DATA_HOME"))
			{
				directory = (fs::path(xdg_data_home) / "surrealengine").string();
			}
			candidates.push_back((fs::path(directory) / "SurrealEngine.pk3").string());
			candidates.push_back((fs::path(home) / ".surrealengine" / "SurrealEngine.pk3").string());
		}
#endif
		mz_bool result = MZ_FALSE;
		std::string tried;
		for (const auto& path : candidates)
		{
			if (!tried.empty())
				tried += "; ";
			tried += path;
			result = mz_zip_reader_init_file(&widgetResources, path.c_str(), 0);
			if (result)
				break;
		}
		if (!result)
		{
			mz_zip_reader_end(&widgetResources);
			Exception::Throw("Could not open SurrealEngine.pk3 (tried: " + tried + ")");
		}
	}

	~ResourceLoaderPK3()
	{
		mz_zip_reader_end(&widgetResources);
	}

	std::vector<SingleFontData> LoadFont(const std::string& name) override
	{
		std::vector<SingleFontData> fonts;
		fonts.resize(3);
		TryLoadWidgetFile("noto/notosans-regular.ttf", fonts[0].fontdata);
		TryLoadWidgetFile("noto/notosansarmenian-regular.ttf", fonts[1].fontdata);
		TryLoadWidgetFile("noto/notosansgeorgian-regular.ttf", fonts[2].fontdata);
		return fonts;
	}

	std::vector<uint8_t> ReadAllBytes(const std::string& filename) override
	{
		std::vector<uint8_t> buffer;
		if (!TryLoadWidgetFile(filename, buffer))
			Exception::Throw("Could not load " + filename);
		return buffer;
	}

private:
	bool TryLoadWidgetFile(const std::string& name, std::vector<uint8_t>& buffer)
	{
		buffer.clear();

		mz_uint32 fileIndex = 0;
		if (!mz_zip_reader_locate_file_v2(&widgetResources, name.c_str(), nullptr, 0, &fileIndex))
		{
			// The fast search is case sensitive. Scan once, ignoring case,
			// so noto/NotoSans-Regular.ttf also matches the lower case name.
			bool found = false;
			for (mz_uint32 i = 0; i < mz_zip_reader_get_num_files(&widgetResources); i++)
			{
				mz_zip_archive_file_stat stat = {};
				if (!mz_zip_reader_file_stat(&widgetResources, i, &stat) || !stat.m_filename)
					continue;
				std::string entry = stat.m_filename;
				std::string wanted = name;
				for (char& c : entry) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				for (char& c : wanted) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				if (entry == wanted)
				{
					fileIndex = i;
					found = true;
					break;
				}
			}
			if (!found)
				return false;
		}

		mz_zip_archive_file_stat stat = {};
		if (!mz_zip_reader_file_stat(&widgetResources, fileIndex, &stat))
			return false;

		buffer.resize(stat.m_uncomp_size);
		if (!buffer.empty() && !mz_zip_reader_extract_to_mem(&widgetResources, fileIndex, buffer.data(), buffer.size(), 0))
		{
			buffer.clear();
			return false;
		}
		return true;
	}

	mz_zip_archive widgetResources = {};
};

static std::unique_ptr<DisplayBackend> backend;

void InitWidgetResources(const std::string& theme)
{
	backend = DisplayBackend::TryCreateBackend();
	if (!backend)
		Exception::Throw("No display backend is available (expected SDL2 on Android)");
	DisplayBackend::Set(std::move(backend));

	ResourceLoader::Set(std::make_unique<ResourceLoaderPK3>());

	auto bytes = ResourceData::ReadAllBytes("theme/Theme.css");
	std::string stylesheet((const char*)bytes.data(), bytes.size());
	WidgetTheme::SetTheme(std::make_unique<StylesheetTheme>(stylesheet, theme));
}

void DeinitWidgetResources()
{
	ResourceLoader::Set(nullptr);
	backend.reset();
}
