#include "Precomp.h"
#include "GameApp.h"
#include "Engine.h"
#include "Packages/Extension/Windows/TabGroup/URootWindow.h"
#include "Utils/File.h"
#include "Utils/Logger.h"
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <jni.h>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <deque>
#include <string>
#include <filesystem>

// Root folder of the game data, given by GameActivity through JNI.
static std::string androidGameFolder;

// Render device and target FPS chosen in the Android launcher. These are
// applied before the engine starts so the matching device is used.
static std::string androidRenderer = "OpenGL";
static int androidTargetFps = 60;
static bool androidOptimize = true;

std::string GetAndroidGameFolder()
{
	return androidGameFolder;
}

std::string GetAndroidRenderer()
{
	return androidRenderer;
}

int GetAndroidTargetFps()
{
	return androidTargetFps;
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetGameFolder(JNIEnv* env, jclass, jstring path)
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

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetRenderer(JNIEnv* env, jclass, jstring renderer)
{
	androidRenderer = "OpenGL";
	if (!renderer)
		return;
	const char* chars = env->GetStringUTFChars(renderer, nullptr);
	if (chars)
	{
		androidRenderer = chars;
		env->ReleaseStringUTFChars(renderer, chars);
	}
	setenv("SE_RENDERER", androidRenderer.c_str(), 1);
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetTargetFps(JNIEnv*, jclass, jint fps)
{
	androidTargetFps = (fps > 0) ? (int)fps : 60;
	std::string text = std::to_string(androidTargetFps);
	setenv("SE_TARGET_FPS", text.c_str(), 1);
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetOptimize(JNIEnv*, jclass, jboolean value)
{
	androidOptimize = (value == JNI_TRUE);
	setenv("SE_OPTIMIZE", androidOptimize ? "1" : "0", 1);
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetLanMode(JNIEnv* env, jclass, jstring value)
{
	if (!value) { setenv("SE_LAN_MODE", "", 1); return; }
	const char* chars = env->GetStringUTFChars(value, nullptr);
	if (chars) { setenv("SE_LAN_MODE", chars, 1); env->ReleaseStringUTFChars(value, chars); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetLanMap(JNIEnv* env, jclass, jstring value)
{
	if (!value) { setenv("SE_LAN_MAP", "", 1); return; }
	const char* chars = env->GetStringUTFChars(value, nullptr);
	if (chars) { setenv("SE_LAN_MAP", chars, 1); env->ReleaseStringUTFChars(value, chars); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetLanJoinIp(JNIEnv* env, jclass, jstring value)
{
	if (!value) { setenv("SE_LAN_JOIN_IP", "", 1); return; }
	const char* chars = env->GetStringUTFChars(value, nullptr);
	if (chars) { setenv("SE_LAN_JOIN_IP", chars, 1); env->ReleaseStringUTFChars(value, chars); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeSetLanPort(JNIEnv*, jclass, jint value)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "%d", value > 0 ? (int)value : 7777);
	setenv("SE_LAN_PORT", buf, 1);
}

// Returns the last error lines and the last engine log lines as plain text.
// GameActivity shows this text in the DATA dialog, so the user can read the
// exact missing file path on the phone and save it to a file.
extern "C" JNIEXPORT jstring JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeGetRecentLog(JNIEnv* env, jclass, jint maxLines)
{
	int wanted = maxLines > 0 ? (int)maxLines : 120;

	std::string text = "=== Last errors ===\n";
	text += GetRecentErrorText(wanted);

	text += "\n=== Engine log (last lines) ===\n";
	std::deque<std::string> tail;
	for (const LogMessageLine& line : Logger::Get()->GetLog())
	{
		const std::string source = line.Source.empty() ? "<Surreal Engine>" : line.Source;
		tail.push_back(source + ": " + line.Text);
		while (tail.size() > 60)
			tail.pop_front();
	}
	if (tail.empty())
		text += "(no engine log lines yet)\n";
	else
		for (const std::string& line : tail)
			text += line + "\n";

	return env->NewStringUTF(text.c_str());
}

// Menu state is updated on the engine thread and read from the Android UI
// thread. The UI thread must never walk the window tree itself because the
// engine can add or remove windows at the same time.
static std::atomic<bool> androidMenuOpen(false);

// Tells whether the game is showing a menu or dialog right now.
// Runs on the engine thread once per frame.
void UpdateAndroidMenuState()
{
	bool open = false;
	std::string detail;
	if (engine && engine->dxRootWindow)
	{
		URootWindow* root = engine->dxRootWindow;
		open = root->IsModalOpen();
		// The main menu, options and multiplayer screens are plain windows
		// under the root window (not modal), so a visible child window
		// also counts as a menu. The in-game HUD is drawn on the canvas,
		// not on a window.
		for (UWindow* cur = root->firstChild(); cur; cur = cur->nextSibling())
		{
			if (cur->bIsVisible() && cur->Width() > 32.0f && cur->Height() > 32.0f)
				open = true;
			if (cur->bIsVisible())
			{
				detail += " " + UObject::GetUClassFullName(cur).ToString();
				detail += "[" + std::to_string((int)cur->Width()) + "x" + std::to_string((int)cur->Height()) + "]";
			}
		}
	}
	bool previous = androidMenuOpen.exchange(open);
	if (previous != open)
	{
		LogMessage(std::string("MenuState: ") + (open ? "open" : "closed") + detail);
	}
}

// Reports whether a menu or dialog is currently open in the game UI.
// TouchOverlayView uses this to hide the on-screen action buttons
// (JUMP, DUCK, FIRE) while the player is in a menu, and to let touches
// reach the menu buttons.
extern "C" JNIEXPORT jboolean JNICALL
Java_org_surrealengine_xcomenforcer_GameActivity_nativeIsMenuOpen(JNIEnv*, jclass)
{
	return androidMenuOpen.load() ? JNI_TRUE : JNI_FALSE;
}

// SDLActivity starts this function on its own thread. The arguments come from
// GameActivity.getArguments(): the path of the game folder.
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
	// home folder. GameActivity already sets HOME to the app folder; this is only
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
