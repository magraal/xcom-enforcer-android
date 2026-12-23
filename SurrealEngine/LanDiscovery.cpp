#include "Precomp.h"
#include "LanDiscovery.h"
#include "Utils/Logger.h"

#ifdef WIN32
#include <WinSock2.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
static int closesocket(int fd) { return close(fd); }
#endif

static void SetNonBlocking(int sock)
{
	if (sock == -1)
		return;
#ifdef WIN32
	u_long nonblocking = 1;
	ioctlsocket(sock, FIONBIO, &nonblocking);
#else
	int nonblocking = 1;
	ioctl(sock, FIONBIO, &nonblocking);
#endif
}

LanDiscovery::~LanDiscovery()
{
	Stop();
}

void LanDiscovery::Start(int gamePort, const std::string& mapName, const std::string& beaconProduct)
{
	Stop();

	GamePort = (gamePort > 0 && gamePort <= 65535) ? gamePort : 7777;
	QueryPort = (GamePort < 65535) ? GamePort + 1 : GamePort;
	MapName = mapName.empty() ? "Unknown" : mapName;
	Product = beaconProduct.empty() ? "xcomenforcer" : beaconProduct;

	gameSocket = OpenSocket(GamePort);
	querySocket = OpenSocket(QueryPort);

	if (gameSocket != -1 || querySocket != -1)
	{
		LogMessage("LAN discovery listening on UDP " + std::to_string(GamePort)
			+ " (beacon) and UDP " + std::to_string(QueryPort) + " (query)");
	}
	else
	{
		LogMessage("LAN discovery could not bind UDP ports "
			+ std::to_string(GamePort) + "/" + std::to_string(QueryPort));
	}
}

int LanDiscovery::OpenSocket(int port)
{
	int sock = (int)socket(AF_INET, SOCK_DGRAM, 0);
	if (sock == -1)
		return -1;

	// Allow clean re-bind on the same port (host/join retries, map changes).
	int reuse = 1;
	setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
	// Allow broadcast discovery packets.
	int broadcast = 1;
	setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char*)&broadcast, sizeof(broadcast));

	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = INADDR_ANY; // bind on all interfaces, including Wi-Fi
	addr.sin_port = htons((uint16_t)port);

	if (bind(sock, (const sockaddr*)&addr, sizeof(addr)) == -1)
	{
		LogMessage("LAN discovery: could not bind UDP port " + std::to_string(port) + " (errno " + std::to_string(errno) + ")");
		closesocket(sock);
		return -1;
	}

	SetNonBlocking(sock);
	return sock;
}

void LanDiscovery::Stop()
{
	if (gameSocket != -1)
	{
		closesocket(gameSocket);
		gameSocket = -1;
	}
	if (querySocket != -1)
	{
		closesocket(querySocket);
		querySocket = -1;
	}
}

void LanDiscovery::Tick()
{
	if (gameSocket == -1 && querySocket == -1)
		return;

	for (int i = 0; i < 2; i++)
	{
		int sock = (i == 0) ? gameSocket : querySocket;
		if (sock == -1)
			continue;

		// Drain all pending packets without blocking.
		for (;;)
		{
			sockaddr_in from;
			memset(&from, 0, sizeof(from));
#ifdef WIN32
			int fromlen = sizeof(from);
#else
			socklen_t fromlen = sizeof(from);
#endif
			char buffer[1024];
			int n = (int)recvfrom(sock, buffer, sizeof(buffer), 0, (sockaddr*)&from, &fromlen);
			if (n <= 0)
				break;
			std::string data(buffer, (size_t)n);
			HandlePacket(sock, from, data);
		}
	}
}

static std::string TrimPacket(const std::string& data)
{
	size_t start = 0;
	while (start < data.size() && (data[start] == ' ' || data[start] == '\t' || data[start] == '\r' || data[start] == '\n' || data[start] == '\0'))
		start++;
	size_t end = data.size();
	while (end > start && (data[end - 1] == ' ' || data[end - 1] == '\t' || data[end - 1] == '\r' || data[end - 1] == '\n' || data[end - 1] == '\0'))
		end--;
	return data.substr(start, end - start);
}

void LanDiscovery::HandlePacket(int sock, const struct sockaddr_in& from, const std::string& data)
{
	std::string text = TrimPacket(data);
	if (text.empty())
		return;

	// Unreal 1 LAN browser discovery: report query port.
	if (text == "REPORTQUERY" || text == "XCOMENFORCER_DISCOVER")
	{
		std::string reply = Product + " " + std::to_string(QueryPort);
		SendReply(sock, from, reply);
		return;
	}
	if (text == "REPORT")
	{
		// Older beacon protocol: product, game port and map in one line.
		std::string reply = Product + " " + std::to_string(GamePort) + " " + MapName;
		SendReply(sock, from, reply);
		return;
	}

	// GameSpy query protocol used by server browsers (for example "\status\").
	if (text[0] == '\\' || text[0] == '\xFE' || text[0] == '\xEF')
	{
		std::string reply;
		reply += "\\gamename\\" + Product;
		reply += "\\gamever\\" + std::to_string(420);
		reply += "\\hostname\\X-COM Enforcer Server";
		reply += "\\hostport\\" + std::to_string(GamePort);
		reply += "\\mapname\\" + MapName;
		reply += "\\gametype\\CoopGame";
		reply += "\\numplayers\\1";
		reply += "\\maxplayers\\4";
		reply += "\\gamemode\\openplaying";
		reply += "\\queryid\\1.1";
		reply += "\\final\\";
		SendReply(sock, from, reply);
		return;
	}
}

void LanDiscovery::SendReply(int sock, const struct sockaddr_in& to, const std::string& text)
{
	if (sock == -1)
		return;
	sendto(sock, text.c_str(), (int)text.size(), 0, (const sockaddr*)&to, sizeof(to));
}
