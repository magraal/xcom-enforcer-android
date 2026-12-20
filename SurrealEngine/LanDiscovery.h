#pragma once

#include <string>
#include <cstdint>

// Local LAN discovery and query responder for a listen server.
//
// It uses the same protocol as the Unreal 1 UBrowser LAN tab:
// - UDP game port (default 7777): answers "REPORTQUERY" with
//   "<BeaconProduct> <query port>".
// - UDP query port (default 7778): answers GameSpy query strings such as
//   "\status\" and "\info\".
//
// Both sockets bind to 0.0.0.0 with SO_REUSEADDR and SO_BROADCAST, and are
// closed when the listen server stops or the map is unloaded.
class LanDiscovery
{
public:
	LanDiscovery() = default;
	~LanDiscovery();

	void Start(int gamePort, const std::string& mapName, const std::string& beaconProduct);
	void Stop();
	void Tick();

	bool IsRunning() const { return gameSocket != -1 || querySocket != -1; }
	int GamePort = 7777;
	int QueryPort = 7778;

private:
	int OpenSocket(int port);
	void HandlePacket(int sock, const struct sockaddr_in& from, const std::string& data);
	void SendReply(int sock, const struct sockaddr_in& to, const std::string& text);

	int gameSocket = -1;
	int querySocket = -1;
	std::string MapName = "Unknown";
	std::string Product = "xcomenforcer";
};
