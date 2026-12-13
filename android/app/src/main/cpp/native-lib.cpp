#include <jni.h>
#include <android/log.h>
#include <string>

#define LOG_TAG "XComEnforcer"

static std::string BuildStatus()
{
	std::string text;
	text += "X-COM: Enforcer port - Android build\n\n";
	text += "Status: engine shell only. The game does not start yet.\n\n";
	text += "Still missing for a playable APK:\n";
	text += "- Android window and input for SurrealWidgets (SDL2 path)\n";
	text += "- Vulkan or OpenGL ES render path check\n";
	text += "- Android audio driver (OpenAL is built for desktop only)\n";
	text += "- Game data storage and picker\n\n";
	text += "Game data goes in the app folder:\n";
	text += "/sdcard/Android/data/org.surrealengine.xcomenforcer/files/Enforcer\n";
	text += "Copy the GOG install there (System, Maps, Textures, Sounds, Music).\n";
	return text;
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_surrealengine_xcomenforcer_MainActivity_getStatus(JNIEnv* env, jclass)
{
	std::string text = BuildStatus();
	__android_log_print(ANDROID_LOG_INFO, LOG_TAG, "%s", text.c_str());
	return env->NewStringUTF(text.c_str());
}
