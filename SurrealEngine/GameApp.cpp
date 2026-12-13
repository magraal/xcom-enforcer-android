
#include "Precomp.h"
#include "Utils/Exception.h"
#include "Utils/Logger.h"
#include "Utils/CommandLine.h"
#include "GameApp.h"
#include "GameFolder.h"
#include "Engine.h"
#include "UI/WidgetResourceData.h"
#include "UI/ErrorWindow/ErrorWindow.h"
#include "UI/Launcher/LauncherWindow.h"
#include "Utils/File.h"
#include <stdexcept>
#include <iostream>
#ifdef __ANDROID__
#define SDL_MAIN_HANDLED
#include <SDL.h>
#endif

int GameApp::main(Array<std::string> args)
{
	InitWidgetResources("dark");

	try
	{
		CommandLine cmd(args);
		commandline = &cmd;

		if (ErrorWindow::CheckCrashReporter())
			return 0;

		if (commandline->HasArg("-h", "--help"))
		{
			std::cout << "SurrealEngine [--url=<mapname>] [--engineversion=X] [Path to game folder]\n";
			return 0;
		}

		int selectedGameIndex = LauncherWindow::ExecModal();
		if (selectedGameIndex >= 0)
		{
			GameLaunchInfo info = GameFolderSelection::GetLaunchInfo(selectedGameIndex);
			Engine engine(info);
			engine.Run();
		}
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "UNCAUGHT EXCEPTION: %s\n", e.what());
		fflush(stderr);
		ErrorWindow::ExecModal(e.what(), Logger::Get()->GetLog());
	}

	DeinitWidgetResources();
	return 0;
}

#ifdef __ANDROID__
int GameApp::runDirect(Array<std::string> args)
{
	// The widget theme comes from SurrealEngine.pk3, which is not in the APK.
	// The game itself does not need it, so a missing file is not fatal here.
	try
	{
		InitWidgetResources("dark");
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "Widget resources not loaded: %s\n", e.what());
		fflush(stderr);
	}

	try
	{
		CommandLine cmd(args);
		commandline = &cmd;

		GameFolderSelection::UpdateList();
		if (GameFolderSelection::Games.empty())
		{
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "X-COM: Enforcer",
				"Game data not found.\n\nCopy the X-COM: Enforcer files to:\n"
				"/sdcard/Android/data/org.surrealengine.xcomenforcer/files/Enforcer\n\n"
				"The folder must hold System, Maps, Textures, Sounds and Music.", nullptr);
			return 0;
		}

		GameLaunchInfo info = GameFolderSelection::GetLaunchInfo(0);
		Engine engine(info);
		engine.Run();
	}
	catch (const std::exception& e)
	{
		fprintf(stderr, "UNCAUGHT EXCEPTION: %s\n", e.what());
		fflush(stderr);
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "X-COM: Enforcer", e.what(), nullptr);
	}

	DeinitWidgetResources();
	return 0;
}
#endif
