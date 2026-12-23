#include "Precomp.h"
#include "UUdpLink.h"
#include "VM/ScriptCall.h"
#include "VM/Frame.h"
#include "Packages/Core/Properties/UStructProperty.h"
#include "Packages/Core/UFunction.h"
#include "Package/PackageManager.h"
#include "Engine.h"

#ifdef WIN32
#include <WinSock2.h>
typedef unsigned long in_addr_t;
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>
static int closesocket(int fd) { return close(fd); }
#endif

// Fires a script event from InternetLink such as ReceivedText(Addr, Text).
static void FireLinkEvent(UObject* self, EventName eventName, const char* eventFunction,
	IpAddr addr, const std::string& text)
{
	UFunction* func = FindEventFunction(self, eventFunction);
	if (!func || func->Properties.size() < 2)
		return;

	UStructProperty* addrProp = UObject::Cast<UStructProperty>(func->Properties[0]);
	if (!addrProp)
		return;

	UStructProperty structProp(NameString(), nullptr, ObjectFlags::NoFlags);
	structProp.Struct = addrProp->Struct;

	CallEvent(self, eventName, {
		ExpressionValue::Variable(&addr, &structProp),
		ExpressionValue::StringValue(text)
	});
}

UUdpLink::UUdpLink(NameString name, UClass* base, ObjectFlags flags) : UInternetLink(name, base, flags)
{
	handle = socket(AF_INET, SOCK_DGRAM, 0);
	if (handle != invalid_socket_value)
	{
#ifdef WIN32
		u_long nonblocking = 1;
		ioctlsocket(handle, FIONBIO, &nonblocking);
#else
		int nonblocking = 1;
		ioctl(handle, FIONBIO, &nonblocking);
#endif
		// Allow broadcast discovery packets (LAN beacon) on this socket even
		// before BindPort is called.
		int broadcast = 1;
		setsockopt(handle, SOL_SOCKET, SO_BROADCAST, (const char*)&broadcast, sizeof(broadcast));
		int reuse = 1;
		setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
	}
}

UUdpLink::~UUdpLink()
{
	if (handle != invalid_socket_value)
		closesocket(handle);
}

void UUdpLink::Tick(float elapsed)
{
	UInternetLink::Tick(elapsed);

	if (handle == invalid_socket_value)
		return;

	// Drain all pending datagrams without blocking.
	for (;;)
	{
		sockaddr_in from;
		memset(&from, 0, sizeof(from));
#ifdef WIN32
		int fromlen = sizeof(from);
#else
		socklen_t fromlen = sizeof(from);
#endif
		char buffer[4096];
		int n = recvfrom(handle, buffer, sizeof(buffer), 0, (sockaddr*)&from, &fromlen);
		if (n <= 0)
			break;

		IpAddr addr;
		addr.Addr = from.sin_addr.s_addr;
		addr.Port = ntohs(from.sin_port);

		std::string text(buffer, (size_t)n);
		DataPending() = n;

		uint8_t mode = LinkMode();
		if (mode == MODE_Line)
		{
			// Split on CR/LF and send each non-empty line.
			size_t start = 0;
			while (start < text.size())
			{
				size_t end = text.find_first_of("\r\n", start);
				if (end == std::string::npos)
					end = text.size();
				if (end > start)
					FireLinkEvent(this, EventName::ReceivedLine, "ReceivedLine", addr, text.substr(start, end - start));
				start = end + 1;
			}
		}
		else if (mode == MODE_Binary)
		{
			// Binary mode is not used by the LAN browser. Keep the data pending
			// for scripts that call ReadBinary.
		}
		else
		{
			FireLinkEvent(this, EventName::ReceivedText, "ReceivedText", addr, text);
		}
	}
}

	int UUdpLink::BindPort(int Port, bool bUseNextAvailable)
{
	if (handle == invalid_socket_value)
		return 0;
	// Default the broadcast address to the limited broadcast address so LAN
	// discovery works even when the package default is zero.
	if (BroadcastAddr() == 0)
		BroadcastAddr() = -1;
	if (Port <= 0 || Port > 65535)
		Port = 7777;

	// Allow clean re-bind on the same port (LAN restarts, host/join retries).
	int reuse = 1;
	setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
	// Let UDP broadcast discovery packets (LAN beacon) through.
	int broadcast = 1;
	setsockopt(handle, SOL_SOCKET, SO_BROADCAST, (const char*)&broadcast, sizeof(broadcast));

	sockaddr_in addr;
	memset(&addr, 0, sizeof(sockaddr_in));
	// Bind to all interfaces so LAN peers on Wi-Fi can reach us.
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = INADDR_ANY;
	addr.sin_port = htons((uint16_t)Port);

	int result = bind(handle, (const sockaddr*)&addr, sizeof(sockaddr_in));
	if (result == -1)
	{
		// Try the next available port if requested.
		if (bUseNextAvailable)
		{
			for (int p = Port + 1; p < Port + 20 && p <= 65535; p++)
			{
				addr.sin_port = htons((uint16_t)p);
				result = bind(handle, (const sockaddr*)&addr, sizeof(sockaddr_in));
				if (result != -1)
					break;
			}
		}
		if (result == -1)
			return 0;
	}

#ifdef WIN32
	int size = sizeof(sockaddr_in);
#else
	socklen_t size = sizeof(sockaddr_in);
#endif
	result = getsockname(handle, (sockaddr*)&addr, &size);
	if (result == -1)
		return 0;

	uint16_t boundPort = ntohs(addr.sin_port);
	LocalIP.Addr = addr.sin_addr.s_addr;
	LocalIP.Port = boundPort;
	this->Port() = boundPort;
	return boundPort;
}

int UUdpLink::ReadBinary(IpAddr& Addr, int Count, uint8_t& B)
{
	// Not used by the LAN browser. Kept as a safe no-op instead of crashing.
	return 0;
}

bool UUdpLink::SendBinary(const IpAddr& Addr, int Count, uint8_t B)
{
	return false;
}

int UUdpLink::ReadText(IpAddr& Addr, std::string& Str)
{
	if (handle == invalid_socket_value)
		return 0;

	sockaddr_in from;
	memset(&from, 0, sizeof(from));
#ifdef WIN32
	int fromlen = sizeof(from);
#else
	socklen_t fromlen = sizeof(from);
#endif
	char buffer[4096];
	// Non-blocking socket: returns -1 when no datagram is waiting.
	int n = recvfrom(handle, buffer, sizeof(buffer), 0, (sockaddr*)&from, &fromlen);
	if (n <= 0)
		return 0;

	Addr.Addr = from.sin_addr.s_addr;
	Addr.Port = ntohs(from.sin_port);
	Str.assign(buffer, (size_t)n);
	DataPending() = 0;
	return n;
}

bool UUdpLink::SendText(const IpAddr& Addr, const std::string& Str)
{
	if (handle == invalid_socket_value)
		return false;
	if (Str.size() > 0x7ffffff0)
		return false;

	sockaddr_in addr;
	memset(&addr, 0, sizeof(sockaddr_in));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = (uint32_t)Addr.Addr;
	// IpAddr.Port is stored in host byte order by UnrealScript.
	addr.sin_port = htons((uint16_t)Addr.Port);

	std::string msg = Str;
	if (LinkMode() == MODE_Line)
		msg += "\r\n";

	int result = sendto(handle, msg.c_str(), (int)msg.size(), 0, (const sockaddr*)&addr, sizeof(sockaddr_in));
	LastError = (result == -1) ? 1 : 0;
	// Unreal's UdpLink returns false on success (the script comments say so).
	return result == -1;
}
