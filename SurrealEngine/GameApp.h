#pragma once

class GameApp
{
public:
	int main(Array<std::string> args);

#ifdef __ANDROID__
	// Starts the engine on the game folder that the app passes in. Used by the
	// Android library, which has no launcher window.
	int runDirect(Array<std::string> args);
#endif
};
