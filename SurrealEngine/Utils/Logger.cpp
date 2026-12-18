
#include "Precomp.h"
#include "Utils/Logger.h"
#include "Utils/JsonValue.h"
#ifdef __ANDROID__
#include <android/log.h>
#include <unwind.h>
#include <dlfcn.h>
#include <cxxabi.h>
#endif
#include "Utils/File.h"
#include "VM/Frame.h"
#include <unordered_set>

#ifdef __ANDROID__
struct BacktraceState
{
	void* addrs[24];
	int count = 0;
};

static _Unwind_Reason_Code CollectBacktraceFrame(_Unwind_Context* ctx, void* arg)
{
	BacktraceState* state = static_cast<BacktraceState*>(arg);
	if (state->count >= 24)
		return _URC_END_OF_STACK;
	uintptr_t ip = _Unwind_GetIP(ctx);
	if (ip == 0)
		return _URC_NO_REASON;
	state->addrs[state->count++] = reinterpret_cast<void*>(ip);
	return _URC_NO_REASON;
}
#endif

void LogBacktrace(const std::string& tag)
{
#ifdef __ANDROID__
	BacktraceState state;
	_Unwind_Backtrace(CollectBacktraceFrame, &state);
	for (int i = 0; i < state.count; i++)
	{
		Dl_info info = {};
		std::string name = "?";
		if (dladdr(state.addrs[i], &info) && info.dli_sname)
		{
			int status = 0;
			char* demangled = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
			if (demangled && status == 0)
			{
				name = demangled;
				free(demangled);
			}
			else
			{
				name = info.dli_sname;
				free(demangled);
			}
		}
		__android_log_print(ANDROID_LOG_DEBUG, "XComEnforcer", "%s: #%d %s", tag.c_str(), i, name.c_str());
	}
#else
	(void)tag;
#endif
}

void LogMessage(const std::string& message)
{
	Logger::Get()->LogMessage(message);
}

void LogUnimplemented(const std::string& message)
{
	Logger::Get()->LogUnimplemented(message);
}

void Logger::LogMessage(const std::string& message)
{
	if (!Frame::Callstack.empty() && Frame::Callstack.back()->GetFunc())
	{
		std::string name;

		if (Frame::Callstack.size() > 1)
		{
			UStruct* func = Frame::Callstack[Frame::Callstack.size() - 2]->GetFunc();
			for (UStruct* s = func; s != nullptr; s = s->StructParent)
			{
				if (name.empty())
					name = s->Name.ToString();
				else
					name = s->Name.ToString() + "." + name;
			}
		}
		else
		{
			name = UObject::GetUClassFullName(Frame::Callstack.front()->GetUObject()).ToString();
		}

		for (const std::string& text : SplitNewlines(message))
		{
			LogMessageLine line;
			line.Time = time;
			line.Source = name;
			line.Text = text;
			Log.push_back(std::move(line));
			if (printLogDebugger)
				printLogDebugger(Log.back());
#ifdef __ANDROID__
			__android_log_print(ANDROID_LOG_DEBUG, "XComEnforcer", "%s", text.c_str());
#endif
		}
	}
	else
	{
		for (const std::string& text : SplitNewlines(message))
		{
			LogMessageLine line;
			line.Time = time;
			line.Text = text;
			Log.push_back(std::move(line));
			if (printLogDebugger)
				printLogDebugger(Log.back());
#ifdef __ANDROID__
			__android_log_print(ANDROID_LOG_DEBUG, "XComEnforcer", "%s", text.c_str());
#endif
		}
	}
}

void Logger::LogUnimplemented(const std::string& message)
{
	static std::unordered_set<std::string> seenMessages;
	if (seenMessages.insert(message).second)
	{
		LogMessage("Unimplemented: " + message);
	}
}

std::vector<std::string> Logger::SplitNewlines(const std::string& str)
{
	std::vector<std::string> lines;
	size_t pos = 0;
	for (size_t i = 0, count = str.size(); i < count; i++)
	{
		if (str[i] == '\n')
		{
			lines.push_back(str.substr(pos, i - pos));
			if (!lines.back().empty() && lines.back().back() == '\r')
				lines.back().pop_back();
			pos = i + 1;
		}
	}
	lines.push_back(str.substr(pos));
	if (!lines.back().empty() && lines.back().back() == '\r')
		lines.back().pop_back();
	return lines;
}

Logger* Logger::Get()
{
	static Logger logger;
	return &logger;
}

void Logger::SaveLog(const std::string& filename)
{
	// We want this formatted in a specific way so its reasonably readable both by humans and still by a json parser.
	std::string json = "[";
	bool firstLine = true;
	for (const LogMessageLine& line : Log)
	{
		if (!firstLine)
			json += ',';
		firstLine = false;
		json += '\n';
		JsonValue logMessage = JsonValue::array();
		logMessage.items().push_back(JsonValue::number(line.Time));
		logMessage.items().push_back(JsonValue::string(line.Source));
		logMessage.items().push_back(JsonValue::string(line.Text));
		json += logMessage.to_json(false);
	}
	json += "\n]\n";
	File::write_all_text(filename, json);
}

void Logger::SaveLogAsPlaintext(const std::string& filename) const
{
	std::string finalLog;

	for (const LogMessageLine& line : Log)
	{
		const auto source = line.Source.empty() ? "<Surreal Engine>" : line.Source;
		finalLog += "[" + std::to_string(line.Time) + "] " + source + ": " + line.Text + "\n";
	}

	try
	{
		// Parent folder may not exist on a fresh install (Android app data).
		fs::path target(filename);
		if (target.has_parent_path())
			Directory::create(target.parent_path().string());
		File::write_all_text(filename, finalLog);
	}
	catch (...)
	{
		// A log file is nice to have. It must never stop the game.
	}
}


std::list<LogMessageLine> Logger::LoadLog(const std::string& filename)
{
	std::list<LogMessageLine> log;
	JsonValue json = JsonValue::parse(File::read_all_text(filename));
	for (const JsonValue& logMessage : json.items())
	{
		LogMessageLine line;
		line.Time = logMessage.at(0).to_float();
		line.Source = logMessage.at(1).to_string();
		line.Text = logMessage.at(2).to_string();
		log.push_back(std::move(line));
	}
	return log;
}
