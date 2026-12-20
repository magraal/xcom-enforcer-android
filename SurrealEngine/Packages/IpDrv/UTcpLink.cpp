#include "Precomp.h"
#include "UTcpLink.h"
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
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>
static int closesocket(int fd) { return close(fd); }
#endif

static void FireTcpTextEvent(UObject* self, EventName eventName, const char* eventFunction, const std::string& text)
{
	UFunction* func = FindEventFunction(self, eventFunction);
	if (!func || func->Properties.size() == 0)
		return;

	CallEvent(self, eventName, { ExpressionValue::StringValue(text) });
}

static void SetNonBlocking(socket_t handle)
{
	if (handle == invalid_socket_value)
		return;
#ifdef WIN32
	u_long nonblocking = 1;
	ioctlsocket(handle, FIONBIO, &nonblocking);
#else
	int nonblocking = 1;
	ioctl(handle, FIONBIO, &nonblocking);
#endif
}

static socket_t CreateTcpSocket()
{
	socket_t handle = socket(AF_INET, SOCK_STREAM, 0);
	SetNonBlocking(handle);
	return handle;
}

UTcpLink::UTcpLink(NameString name, UClass* base, ObjectFlags flags) : UInternetLink(name, base, flags)
{
	handle = CreateTcpSocket();
}

UTcpLink::~UTcpLink()
{
	if (handle != invalid_socket_value)
		closesocket(handle);
}

void UTcpLink::Tick(float elapsed)
{
	UInternetLink::Tick(elapsed);

	if (handle == invalid_socket_value)
		return;

	if (connecting)
	{
		fd_set writefds;
		FD_ZERO(&writefds);
		FD_SET(handle, &writefds);
		timeval tv = { 0, 0 };
		int result = select((int)handle + 1, nullptr, &writefds, nullptr, &tv);
		if (result > 0 && FD_ISSET(handle, &writefds))
		{
			int error = 0;
#ifdef WIN32
			int len = sizeof(error);
#else
			socklen_t len = sizeof(error);
#endif
			getsockopt(handle, SOL_SOCKET, SO_ERROR, (char*)&error, &len);
			if (error == 0)
			{
				connecting = false;
				CallEvent(this, EventName::Opened, {});
			}
			else
			{
				connecting = false;
				closesocket(handle);
				handle = invalid_socket_value;
				CallEvent(this, EventName::Closed, {});
				return;
			}
		}
	}

	// Read all available bytes without blocking.
	for (;;)
	{
		char buffer[4096];
		int n = recv(handle, buffer, sizeof(buffer), 0);
		if (n > 0)
		{
			std::string text(buffer, (size_t)n);
			DataPending() = n;
			uint8_t mode = LinkMode();
			if (mode == MODE_Line)
			{
				size_t start = 0;
				while (start < text.size())
				{
					size_t end = text.find_first_of("\r\n", start);
					if (end == std::string::npos)
						end = text.size();
					if (end > start)
						FireTcpTextEvent(this, EventName::ReceivedLine, "ReceivedLine", text.substr(start, end - start));
					start = end + 1;
				}
			}
			else if (mode != MODE_Binary)
			{
				FireTcpTextEvent(this, EventName::ReceivedText, "ReceivedText", text);
			}
			continue;
		}
		if (n == 0)
		{
			// Remote side closed the connection.
			closesocket(handle);
			handle = invalid_socket_value;
			CallEvent(this, EventName::Closed, {});
			return;
		}
		break;
	}
}

int UTcpLink::BindPort(int Port, bool bUseNextAvailable)
{
	if (handle == invalid_socket_value)
		handle = CreateTcpSocket();
	if (handle == invalid_socket_value)
		return 0;
	if (Port <= 0 || Port > 65535)
		Port = 7777;

	int reuse = 1;
	setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = INADDR_ANY;
	addr.sin_port = htons((uint16_t)Port);

	int result = bind(handle, (const sockaddr*)&addr, sizeof(addr));
	if (result == -1)
	{
		if (bUseNextAvailable)
		{
			for (int p = Port + 1; p < Port + 20 && p <= 65535; p++)
			{
				addr.sin_port = htons((uint16_t)p);
				result = bind(handle, (const sockaddr*)&addr, sizeof(addr));
				if (result != -1)
					break;
			}
		}
		if (result == -1)
			return 0;
	}

#ifdef WIN32
	int size = sizeof(addr);
#else
	socklen_t size = sizeof(addr);
#endif
	if (getsockname(handle, (sockaddr*)&addr, &size) == -1)
		return 0;

	uint16_t boundPort = ntohs(addr.sin_port);
	LocalIP.Addr = addr.sin_addr.s_addr;
	LocalIP.Port = boundPort;
	this->Port() = boundPort;
	return boundPort;
}

bool UTcpLink::Listen()
{
	if (handle == invalid_socket_value)
		return false;
	return listen(handle, 16) == 0;
}

bool UTcpLink::Open(const IpAddr& Addr)
{
	if (handle == invalid_socket_value)
		handle = CreateTcpSocket();
	if (handle == invalid_socket_value)
		return false;

	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = (uint32_t)Addr.Addr;
	addr.sin_port = htons((uint16_t)Addr.Port);

	RemoteAddr() = Addr;
	connecting = true;

	int result = connect(handle, (const sockaddr*)&addr, sizeof(addr));
	if (result == 0)
	{
		connecting = false;
		return true;
	}
#ifdef WIN32
	int error = WSAGetLastError();
	bool inProgress = (error == WSAEWOULDBLOCK) || (error == WSAEINPROGRESS);
#else
	bool inProgress = (errno == EINPROGRESS);
#endif
	if (!inProgress)
	{
		connecting = false;
		closesocket(handle);
		handle = invalid_socket_value;
		return false;
	}
	return true;
}

bool UTcpLink::Close()
{
	connecting = false;
	if (handle != invalid_socket_value)
	{
		closesocket(handle);
		handle = invalid_socket_value;
	}
	return true;
}

bool UTcpLink::IsConnected()
{
	if (handle == invalid_socket_value)
		return false;
	sockaddr_in addr;
#ifdef WIN32
	int len = sizeof(addr);
#else
	socklen_t len = sizeof(addr);
#endif
	return getpeername(handle, (sockaddr*)&addr, &len) == 0;
}

int UTcpLink::ReadBinary(int Count, uint8_t& B)
{
	return 0;
}

int UTcpLink::SendBinary(int Count, uint8_t B)
{
	return 0;
}

int UTcpLink::ReadText(std::string& Str)
{
	if (handle == invalid_socket_value)
		return 0;
	char buffer[4096];
	int n = recv(handle, buffer, sizeof(buffer), 0);
	if (n <= 0)
		return 0;
	Str.assign(buffer, (size_t)n);
	DataPending() = 0;
	return n;
}

int UTcpLink::SendText(const std::string& Str)
{
	if (handle == invalid_socket_value)
		return 0;
	if (Str.size() > 0x7ffffff0)
		return 0;

	std::string msg = Str;
	if (LinkMode() == MODE_Line)
		msg += "\r\n";

#ifdef WIN32
	int result = send(handle, msg.c_str(), (int)msg.size(), 0);
#else
	int result = (int)send(handle, msg.c_str(), msg.size(), MSG_NOSIGNAL);
#endif
	LastError = (result < 0) ? 1 : 0;
	return result > 0 ? result : 0;
}
