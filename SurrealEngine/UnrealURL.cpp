
#include "Precomp.h"
#include "UnrealURL.h"
#include "Engine.h"
#include "Package/PackageManager.h"
#include "Utils/StrTools.h"

UnrealURL::UnrealURL(const UnrealURL& baseURL, const UnrealURL& nextURL)
{
	// To do: this also needs to be able to handle fully qualified URLs for network support

	*this = baseURL;

	// A relative travel URL can carry only options (for example "?restart"
	// or "?game=Enforcer.EnforcerGame"). Keep the base map and portal when
	// the next URL does not name a new one.
	if (!nextURL.Map.empty())
		Map = nextURL.Map;
	if (!nextURL.Portal.empty())
		Portal = nextURL.Portal;

	for (auto& option : nextURL.Options)
		AddOrReplaceOption(option);

	/*
	// Unreal uses relative urls
	if (Map.size() > 8 && Map.substr(0, 8) == "..\\maps\\")
		Map = Map.substr(8);
	*/
}

UnrealURL::UnrealURL(std::string urlString)
{
	// Expected url format on a local game:
	// mapname[#teleporttag][?key1=value1[?key2=value2]...]
	// Or in case of Klingon Honor Guard
	// mapname[/teleporttag][?key1=value1[?key2=value2]...]
	// Note that the options and the teleport tag can be in arbitrary places, as long as the map name comes first.

	// Trim the url string of whitespaces and line endings
	// Fixes the crash during the transition from Temple of Vandora to The Trench in Unreal
	// Due to the exit teleporter pointing to " trench" (with the whitespace at the beginning)
	const char* trimChars = " \t\r\n\"";
	size_t last = urlString.find_last_not_of(trimChars);
	if (last == std::string::npos)
		urlString.clear();
	else
		urlString.erase(last + 1);
	urlString.erase(0, urlString.find_first_not_of(trimChars));

	size_t mapNamePos = StrTools::find_first_of_any(urlString, "?/#");

	Map = urlString.substr(0, mapNamePos);
	// Unreal scripts sometimes use Windows separators in map names.
	for (char& c : Map)
		if (c == '\\')
			c = '/';

	// Parse every option/portal token. The old loop required another separator
	// to exist after a token and therefore silently dropped the last token
	// (for example the final ?game= or ?nextmap= option).
	size_t pos = mapNamePos;
	while (pos != std::string::npos && pos < urlString.size())
	{
		char paramType = urlString[pos]; // '/', '#' or '?'
		size_t begin = pos + 1;
		size_t next = urlString.find_first_of("?/#", begin);
		std::string token = urlString.substr(begin, next == std::string::npos ? std::string::npos : next - begin);
		size_t first = token.find_first_not_of(" \t");
		if (first != std::string::npos)
		{
			token = token.substr(first, token.find_last_not_of(" \t") - first + 1);
			if (paramType == '#' || paramType == '/')
				Portal = token;
			else if (paramType == '?' && !token.empty())
				AddOrReplaceOption(token);
		}
		pos = next;
	}
}

void UnrealURL::AddOrReplaceOption(const std::string& newvalue)
{
	size_t pos = newvalue.find('=');
	if (pos != std::string::npos)
	{
		std::string name = newvalue.substr(0, pos);
		for (char& c : name) c = std::tolower(c);
		for (std::string& option : Options)
		{
			if (option.size() >= name.size() + 1 && option[name.size()] == '=')
			{
				std::string key = option.substr(0, name.size());
				for (char& c : key) c = std::tolower(c);
				if (key == name)
				{
					option = newvalue;
					return;
				}
			}
		}
		Options.push_back(newvalue);
	}
	else
	{
		std::string name = newvalue;
		for (char& c : name) c = std::tolower(c);
		for (std::string& option : Options)
		{
			if (option.size() == name.size())
			{
				std::string key = option;
				for (char& c : key) c = std::tolower(c);
				if (key == name)
				{
					option = newvalue;
					return;
				}
			}
		}
		Options.push_back(newvalue);
	}
}

bool UnrealURL::HasOption(const std::string& name) const
{
	for (const std::string& option : Options)
	{
		if ((option.size() >= name.size() + 1 && option[name.size()] == '=') || option.size() == name.size())
		{
			std::string key = option.substr(0, name.size());
			for (char& c : key) c = std::tolower(c);
			if (key == name)
				return true;
		}
	}
	return false;
}

std::string UnrealURL::GetOption(std::string name) const
{
	for (char& c : name) c = std::tolower(c);

	for (const std::string& option : Options)
	{
		if (option.size() >= name.size() + 1 && option[name.size()] == '=')
		{
			std::string key = option.substr(0, name.size());
			for (char& c : key) c = std::tolower(c);
			if (key == name)
				return option.substr(name.size() + 1);
		}
	}
	return {};
}

std::string UnrealURL::GetAddressURL() const
{
	return Host + ":" + std::to_string(Port);
}

std::string UnrealURL::GetOptions() const
{
	std::string result;
	for (const std::string& option : Options)
	{
		result += "?";
		result += option;
	}
	return result;
}

std::string UnrealURL::GetPortal() const
{
	return Portal;
}

std::string UnrealURL::ToString() const
{
	std::string result;

	if (Protocol != "unreal")
	{
		result += Protocol;
		result += ":";
		if (!Host.empty())
			result += "//";
	}

	if (!Host.empty() || Port != 7777)
	{
		result += Host;
		result += ":";
		result += std::to_string(Port);
		result += "/";
	}

	result += Map;
	result += GetOptions();
	result += GetPortal();

	return result;
}

bool UnrealURL::Empty() const
{
	return Map.empty() && Portal.empty() && Options.empty();
}

void UnrealURL::Clear()
{
	Map.clear();
	Portal.clear();
	Options.clear();
}

