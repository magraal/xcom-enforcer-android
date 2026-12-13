#include "Precomp.h"
#include "GameApp.h"
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <jni.h>
#include <cstdlib>
#include <filesystem>

// Root folder of the game data, given by MainActivity through JNI.
static std::string androidGameFolder;

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_MainActivity_nativeSetGameFolder(JNIEnv* env, jclass, jstring path)
{
	androidGameFolder.clear();
	if (!path)
		return;

	const char* chars = env->GetStringUTFChars(path, nullptr);
	if (chars)
	{
		androidGameFolder = chars;
		env->ReleaseStringUTFChars(path, chars);
	}
}

// SDLActivity starts this function on its own thread. The arguments come from
// MainActivity.getArguments(): the path of the game folder.
extern "C" int SDL_main(int argc, char** argv)
{
	Array<std::string> args;
	for (int i = 1; i < argc; i++)
		args.push_back(argv[i]);

	// The folder set through JNI wins over the command line.
	if (!androidGameFolder.empty())
	{
		if (args.empty())
			args.push_back(androidGameFolder);
		else
			args[0] = androidGameFolder;
	}

	// The engine keeps its settings and logs in ~/.config. Android apps have no
	// home folder. MainActivity already sets HOME to the app folder; this is only
	// a fallback for other entry points.
	if (!getenv("HOME") && !args.empty())
	{
		std::error_code ec;
		auto appFolder = std::filesystem::path(args[0]).parent_path();
		if (!appFolder.empty())
			setenv("HOME", appFolder.string().c_str(), 1);
	}

	GameApp app;
	return app.runDirect(args);
}
