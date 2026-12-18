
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
#include <filesystem>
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
	// The engine needs widget resources (PK3) and a display backend before it
	// can open a window. Without them DisplayWindow::Create crashes. Stop with
	// a readable message instead of going on with a null backend.
	try
	{
		InitWidgetResources("dark");
	}
	catch (const std::exception& e)
	{
		std::string message = std::string("The game UI could not start: ") + e.what();
		LogErrorToLogcat(message);
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "X-COM: Enforcer", message.c_str(), nullptr);
		for (;;)
			SDL_Delay(1000);
	}

	try
	{
		CommandLine cmd(args);
		commandline = &cmd;

		GameFolderSelection::UpdateList();
		if (GameFolderSelection::Games.empty())
		{
			std::string folder = args.empty() ? std::string("(no folder given)") : args[0];
			std::string missing = GameFolderSelection::MissingSubFolders(folder);
			std::string message =
				"Game data not found in:\n" + folder + "\n\n";
			if (!missing.empty())
				message += "Missing sub folders: " + missing + "\n\n";
			message +=
				"The folder must hold System, Maps, Textures and Sounds.\n"
				"Small and large letters are both fine.\n\n"
				"Tap SELECT FOLDER in the top left corner and choose the folder.";
			LogErrorToLogcat(message);
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "X-COM: Enforcer", message.c_str(), nullptr);

			// Keep the process alive so the DATA button can pick another folder.
			// Choosing a folder restarts the app.
			for (;;)
				SDL_Delay(1000);
		}

		GameLaunchInfo info = GameFolderSelection::GetLaunchInfo(0);
		Engine engine(info);
		engine.Run();
	}
	catch (const std::exception& e)
	{
		// Show the missing file or package on the screen and in the log.
		LogErrorToLogcat(std::string("The game stopped: ") + e.what());

		// Save the full engine log next to the game data so the phone user can
		// open it with a file manager and send it. The in-game LOG button is
		// not reachable when the game stops.
		try
		{
			std::string crashLog;
			if (!args.empty())
				crashLog = (std::filesystem::path(args[0]) / "XComEnforcer-crash-log.txt").string();
			else
				crashLog = (Directory::localAppData() / "SurrealEngine/SE-Log-LastRun.txt").string();
			Logger::Get()->SaveLogAsPlaintext(crashLog);
		}
		catch (...)
		{
		}

		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "X-COM: Enforcer", e.what(), nullptr);
	}

	DeinitWidgetResources();
	return 0;
}
#endif
