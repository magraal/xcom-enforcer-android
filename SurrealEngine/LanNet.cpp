#include "Precomp.h"
#include "LanNet.h"
#include "Engine.h"
#include "Utils/Logger.h"
#include "Packages/Engine/Actors/UActor.h"
#include "Packages/Engine/UViewport.h"
#include "Packages/Engine/Actors/Pawn/UPawn.h"
#include "Packages/Engine/Actors/Pawn/UPlayerPawn.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Actors/Info/UGameInfo.h"
#include "Packages/Engine/Actors/Info/UPlayerReplicationInfo.h"
#include "Packages/Engine/Resources/Level/ULevel.h"
#include "Collision/TopLevel/CollisionSystem.h"
#include "Packages/Core/UClass.h"
#include "Packages/Core/UObject.h"
#include "Package/Package.h"
#include "Package/PackageManager.h"

#ifdef WIN32
#include <WinSock2.h>
#include <Ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET NetSocket;
static const NetSocket InvalidSocket = INVALID_SOCKET;
static void CloseNetSocket(NetSocket s) { closesocket(s); }
static bool WouldBlock() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR; }
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
typedef int NetSocket;
static const NetSocket InvalidSocket = -1;
static void CloseNetSocket(NetSocket s) { close(s); }
static bool WouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR; }
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

#include <chrono>
#include <cmath>
#include <cstring>
#include <algorithm>

// ---------------------------------------------------------------------------
// Wire protocol constants

static const uint8_t MSG_HELLO = 1;
static const uint8_t MSG_READY = 2;
static const uint8_t MSG_PLAYER_STATE = 3;

static const uint8_t MSG_WELCOME = 0x81;
static const uint8_t MSG_REJECT = 0x82;
static const uint8_t MSG_SNAPSHOT = 0x83;

static const uint32_t PROTOCOL_VERSION = 1;
static const size_t MAX_PAYLOAD = 2 * 1024 * 1024;

class NetWriter
{
public:
	std::vector<uint8_t> buf;

	void U8(uint8_t v) { buf.push_back(v); }
	void U16(uint16_t v)
	{
		buf.push_back((uint8_t)(v & 0xff));
		buf.push_back((uint8_t)((v >> 8) & 0xff));
	}
	void U32(uint32_t v)
	{
		buf.push_back((uint8_t)(v & 0xff));
		buf.push_back((uint8_t)((v >> 8) & 0xff));
		buf.push_back((uint8_t)((v >> 16) & 0xff));
		buf.push_back((uint8_t)((v >> 24) & 0xff));
	}
	void I32(int32_t v) { U32((uint32_t)v); }
	void F32(float v)
	{
		uint32_t u;
		memcpy(&u, &v, 4);
		U32(u);
	}
	void Str(const std::string& s)
	{
		size_t n = std::min<size_t>(s.size(), 65535);
		U16((uint16_t)n);
		buf.insert(buf.end(), s.begin(), s.begin() + n);
	}
	void Vec3(const vec3& v) { F32(v.x); F32(v.y); F32(v.z); }
	void Rot(const Rotator& r) { I32(r.Pitch); I32(r.Yaw); I32(r.Roll); }
};

class NetReader
{
public:
	NetReader(const uint8_t* data, uint32_t size) : data(data), size(size) {}

	bool ok = true;

	uint8_t U8()
	{
		if (!Need(1)) return 0;
		return data[pos++];
	}
	uint16_t U16()
	{
		if (!Need(2)) return 0;
		uint16_t v = (uint16_t)data[pos] | ((uint16_t)data[pos + 1] << 8);
		pos += 2;
		return v;
	}
	uint32_t U32()
	{
		if (!Need(4)) return 0;
		uint32_t v = (uint32_t)data[pos] | ((uint32_t)data[pos + 1] << 8)
			| ((uint32_t)data[pos + 2] << 16) | ((uint32_t)data[pos + 3] << 24);
		pos += 4;
		return v;
	}
	int32_t I32() { return (int32_t)U32(); }
	float F32()
	{
		uint32_t u = U32();
		float v;
		memcpy(&v, &u, 4);
		return v;
	}
	std::string Str()
	{
		uint16_t n = U16();
		if (!ok || !Need(n)) return {};
		std::string s((const char*)data + pos, n);
		pos += n;
		return s;
	}
	vec3 Vec3() { float x = F32(), y = F32(), z = F32(); return vec3(x, y, z); }
	Rotator Rot() { int p = I32(), y = I32(), r = I32(); return Rotator(p, y, r); }

	size_t Remaining() const { return size - pos; }
	bool Done() const { return pos >= size; }

private:
	bool Need(size_t n)
	{
		if (pos + n > size)
		{
			ok = false;
			return false;
		}
		return true;
	}

	const uint8_t* data;
	uint32_t size;
	size_t pos = 0;
};

static double NowSeconds()
{
	using namespace std::chrono;
	return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

static void SetNonBlocking(NetSocket s)
{
#ifdef WIN32
	u_long nonblocking = 1;
	ioctlsocket(s, FIONBIO, &nonblocking);
#else
	int flags = fcntl(s, F_GETFL, 0);
	if (flags != -1)
		fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

static void SetNoDelay(NetSocket s)
{
	int one = 1;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
}

static void WriteFrame(std::vector<uint8_t>& out, uint8_t type, const std::vector<uint8_t>& payload)
{
	uint32_t len = (uint32_t)payload.size();
	out.push_back(type);
	out.push_back((uint8_t)(len & 0xff));
	out.push_back((uint8_t)((len >> 8) & 0xff));
	out.push_back((uint8_t)((len >> 16) & 0xff));
	out.push_back((uint8_t)((len >> 24) & 0xff));
	out.insert(out.end(), payload.begin(), payload.end());
}

// Returns false on a hard socket error.
static bool FlushSendQueue(NetSocket sock, std::vector<uint8_t>& queue, size_t& offset)
{
	if (sock == InvalidSocket)
		return false;
	while (offset < queue.size())
	{
		size_t remaining = queue.size() - offset;
		int n = (int)send(sock, (const char*)queue.data() + offset, (int)remaining, MSG_NOSIGNAL);
		if (n > 0)
		{
			offset += (size_t)n;
			continue;
		}
		if (n < 0 && WouldBlock())
			break;
		return false;
	}
	if (offset == queue.size())
	{
		queue.clear();
		offset = 0;
	}
	else if (offset > 65536)
	{
		queue.erase(queue.begin(), queue.begin() + offset);
		offset = 0;
	}
	return true;
}

static bool ResolveIPv4(const std::string& host, int port, sockaddr_in& out)
{
	memset(&out, 0, sizeof(out));
	out.sin_family = AF_INET;
	out.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host.c_str(), &out.sin_addr) == 1)
		return true;

	addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	addrinfo* result = nullptr;
	if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result)
		return false;
	out.sin_addr = ((sockaddr_in*)result->ai_addr)->sin_addr;
	freeaddrinfo(result);
	return true;
}

static void WriteStateFields(NetWriter& w, const NetActorState& s)
{
	w.U8((uint8_t)((s.pawn ? 4 : 0) | (s.hidden ? 8 : 0)));
	w.Vec3(s.loc);
	w.Rot(s.rot);
	w.Vec3(s.vel);
	w.F32(s.drawScale);
	w.U8(s.physics);
	w.Str(s.anim);
	w.F32(s.animFrame);
	w.F32(s.animRate);
	if (s.pawn)
		w.I32(s.health);
}

static bool ReadStateFields(NetReader& r, NetActorState& s)
{
	uint8_t flags = r.U8();
	s.pawn = (flags & 4) != 0;
	s.hidden = (flags & 8) != 0;
	s.loc = r.Vec3();
	s.rot = r.Rot();
	s.vel = r.Vec3();
	s.drawScale = r.F32();
	s.physics = r.U8();
	s.anim = r.Str();
	s.animFrame = r.F32();
	s.animRate = r.F32();
	if (s.pawn)
		s.health = r.I32();
	return r.ok;
}

static NetActorState BuildActorState(UActor* a)
{
	NetActorState s;
	if (!a)
		return s;
	s.loc = a->Location();
	s.rot = a->Rotation();
	s.vel = a->Velocity();
	s.drawScale = a->DrawScale();
	s.physics = a->Physics();
	s.hidden = a->bHidden();
	s.anim = a->AnimSequence().ToString();
	s.animFrame = a->AnimFrame();
	s.animRate = a->AnimRate();
	if (UPawn* p = UObject::TryCast<UPawn>(a))
	{
		s.pawn = true;
		s.health = p->Health();
	}
	return s;
}

static bool StatesDiffer(const NetActorState& a, const NetActorState& b)
{
	if (a.pawn != b.pawn || a.hidden != b.hidden || a.physics != b.physics)
		return true;
	const vec3 dl = a.loc - b.loc;
	if (dot(dl, dl) > 0.01f)
		return true;
	const vec3 dv = a.vel - b.vel;
	if (dot(dv, dv) > 0.25f)
		return true;
	if (std::fabs(a.drawScale - b.drawScale) > 0.01f)
		return true;
	if (a.anim != b.anim)
		return true;
	if (std::fabs(a.animFrame - b.animFrame) > 0.005f)
		return true;
	if (std::fabs(a.animRate - b.animRate) > 0.01f)
		return true;
	if (a.pawn && a.health != b.health)
		return true;

	// Rotator components are 16-bit angles.
	auto angleDiff = [](int x, int y) {
		int d = (x - y) & 0xffff;
		if (d > 0x8000) d = 0x10000 - d;
		return d;
	};
	if (angleDiff(a.rot.Pitch, b.rot.Pitch) > 128 || angleDiff(a.rot.Yaw, b.rot.Yaw) > 128 || angleDiff(a.rot.Roll, b.rot.Roll) > 128)
		return true;
	return false;
}

// Actors that are simulated by the host and replicated to clients.
static bool IsReplicatedActor(UActor* a)
{
	if (!a || a->bDeleteMe())
		return false;
	if (a->IsA("Info"))
		return false;
	if (a->bStatic() && !a->IsA("Pawn") && !a->IsA("Projectile") && !a->IsA("Mover"))
		return false;
	if (a->DrawType() == DT_None && a->Physics() == PHYS_None && !a->IsA("Pawn"))
		return false;
	return true;
}

static void MoveActorDirect(UActor* a, const vec3& loc)
{
	if (!a)
		return;
	ULevel* level = a->XLevel();
	if (level)
		level->Collision.RemoveFromCollision(a);
	a->Location() = loc;
	a->OldLocation() = loc;
	if (level)
		level->Collision.AddToCollision(a);
	a->UpdateActorZone();
}

// Host-side move: use SetLocation when possible so touch events fire on the
// authoritative server. Fall back to a direct move if no free spot was found.
static void HostMoveActor(UActor* a, const vec3& loc)
{
	if (!a)
		return;
	if (!a->SetLocation(loc))
		MoveActorDirect(a, loc);
}

static UActor* GetSpawnOwner()
{
	if (!engine)
		return nullptr;
	if (engine->GameInfo)
		return engine->GameInfo;
	if (engine->Level && !engine->Level->Actors.empty())
		return engine->Level->Actors[0];
	return nullptr;
}

// ---------------------------------------------------------------------------
// LanServer

LanServer::~LanServer()
{
	Stop();
}

bool LanServer::Start(int port)
{
	Stop();

	Port = (port > 0 && port <= 65535) ? port : 7777;
	NetSocket s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == InvalidSocket)
	{
		LogMessage("LAN server: could not create TCP socket");
		return false;
	}

	int reuse = 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = INADDR_ANY;
	addr.sin_port = htons((uint16_t)Port);

	if (bind(s, (sockaddr*)&addr, sizeof(addr)) == -1 || listen(s, 8) != 0)
	{
		LogMessage("LAN server: could not listen on TCP port " + std::to_string(Port) + " (errno " + std::to_string(errno) + ")");
		CloseNetSocket(s);
		return false;
	}

	SetNonBlocking(s);
	listenSocket = (int)s;
	nextClientId = 1;
	nextDynamicNetId = 1000000;
	snapshotTimer = 0.0f;
	startTime = NowSeconds();
	LogMessage("LAN server: listening for game clients on TCP port " + std::to_string(Port));
	return true;
}

void LanServer::Stop()
{
	if (listenSocket != -1)
	{
		CloseNetSocket((NetSocket)listenSocket);
		listenSocket = -1;
	}
	for (Client& c : clients)
	{
		if (c.sock != -1)
			CloseNetSocket((NetSocket)c.sock);
		c.sock = -1;
	}
	clients.clear();
	actorNetIds.clear();
	netIdActors.clear();
	nextDynamicNetId = 1000000;
	nextClientId = 1;
}

void LanServer::Tick(float elapsed)
{
	if (listenSocket == -1)
		return;

	AcceptClients();

	for (size_t i = 0; i < clients.size(); )
	{
		Client& c = clients[i];
		ReadClient(c);
		if (!c.connected)
		{
			RemoveClient(i);
			continue;
		}
		if (c.ready && NowSeconds() - c.lastHeard > 15.0)
		{
			LogMessage("LAN server: client '" + c.playerName + "' timed out");
			RemoveClient(i);
			continue;
		}
		i++;
	}

	snapshotTimer += elapsed;
	if (snapshotTimer >= 0.066f)
	{
		snapshotTimer = 0.0f;
		SendSnapshots(elapsed);
	}

	for (Client& c : clients)
	{
		if (c.connected)
			FlushClient(c);
	}
}

void LanServer::AcceptClients()
{
	for (;;)
	{
		sockaddr_in from;
		memset(&from, 0, sizeof(from));
#ifdef WIN32
		int len = sizeof(from);
#else
		socklen_t len = sizeof(from);
#endif
		NetSocket s = accept((NetSocket)listenSocket, (sockaddr*)&from, &len);
		if (s == InvalidSocket)
			break;

		if (clients.size() >= 8)
		{
			CloseNetSocket(s);
			continue;
		}

		SetNonBlocking(s);
		SetNoDelay(s);
		Client c;
		c.sock = (int)s;
		c.lastHeard = NowSeconds();
		clients.push_back(c);

		char ip[64] = {};
		inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
		LogMessage(std::string("LAN server: connection from ") + ip + ":" + std::to_string(ntohs(from.sin_port)));
	}
}

void LanServer::ReadClient(Client& client)
{
	NetSocket s = (NetSocket)client.sock;
	if (s == InvalidSocket)
	{
		client.connected = false;
		return;
	}

	char buf[4096];
	for (;;)
	{
		int n = (int)recv(s, buf, sizeof(buf), 0);
		if (n > 0)
		{
			client.recvBuf.insert(client.recvBuf.end(), buf, buf + n);
			if (client.recvBuf.size() > 4 * 1024 * 1024)
			{
				client.connected = false;
				return;
			}
			continue;
		}
		if (n == 0)
		{
			client.connected = false;
			return;
		}
		if (WouldBlock())
			break;
		client.connected = false;
		return;
	}

	size_t offset = 0;
	while (client.recvBuf.size() - offset >= 5)
	{
		const uint8_t* p = client.recvBuf.data() + offset;
		uint8_t type = p[0];
		uint32_t len = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24);
		if (len > MAX_PAYLOAD)
		{
			client.connected = false;
			return;
		}
		if (client.recvBuf.size() - offset < 5 + (size_t)len)
			break;
		ProcessFrame(client, type, p + 5, len);
		offset += 5 + (size_t)len;
		if (!client.connected)
			return;
	}
	if (offset > 0)
		client.recvBuf.erase(client.recvBuf.begin(), client.recvBuf.begin() + offset);
}

void LanServer::ProcessFrame(Client& client, uint8_t type, const uint8_t* data, uint32_t size)
{
	client.lastHeard = NowSeconds();
	switch (type)
	{
	case MSG_HELLO:
		HandleHello(client, data, size);
		break;
	case MSG_READY:
		HandleReady(client, data, size);
		break;
	case MSG_PLAYER_STATE:
		HandlePlayerState(client, data, size);
		break;
	default:
		break;
	}
}

void LanServer::QueueFrame(Client& client, uint8_t type, NetWriter& writer)
{
	WriteFrame(client.sendBuf, type, writer.buf);
}

void LanServer::FlushClient(Client& client)
{
	if (!FlushSendQueue((NetSocket)client.sock, client.sendBuf, client.sendOffset))
		client.connected = false;
}

void LanServer::SendReject(Client& client, const std::string& reason)
{
	NetWriter w;
	w.Str(reason);
	QueueFrame(client, MSG_REJECT, w);
	FlushClient(client);
	client.connected = false;
}

void LanServer::SendWelcome(Client& client)
{
	NetWriter w;
	w.U32(PROTOCOL_VERSION);
	w.Str(engine && engine->LevelInfo ? engine->LevelInfo->URL.Map : std::string());
	w.U32(client.clientId);
	w.U32(client.ownNetId);
	QueueFrame(client, MSG_WELCOME, w);
}

void LanServer::HandleHello(Client& client, const uint8_t* data, uint32_t size)
{
	if (client.clientId != 0)
		return;

	NetReader r(data, size);
	uint32_t version = r.U32();
	std::string name = r.Str();
	if (!r.ok)
		return;

	if (version != PROTOCOL_VERSION)
	{
		SendReject(client, "protocol version mismatch");
		return;
	}
	if (!engine || !engine->Level || !engine->LevelInfo)
	{
		SendReject(client, "host has no active map");
		return;
	}

	client.playerName = name.empty() ? std::string("Player") : name;
	client.clientId = nextClientId++;
	client.ownNetId = nextDynamicNetId++;
	client.lastHeard = NowSeconds();
	SendWelcome(client);
	LogMessage("LAN server: client '" + client.playerName + "' joined as id "
		+ std::to_string(client.clientId) + ", netId " + std::to_string(client.ownNetId)
		+ ", map " + engine->LevelInfo->URL.Map);
}

void LanServer::HandleReady(Client& client, const uint8_t* data, uint32_t size)
{
	if (client.clientId == 0 || client.ready)
		return;

	NetReader r(data, size);
	client.pawnClass = r.Str();
	NetActorState state;
	if (!ReadStateFields(r, state) || !r.ok)
		return;

	client.ready = true;
	client.lastHeard = NowSeconds();
	UActor* pawn = SpawnProxyPawn(client, state);
	client.proxyPawn = pawn;
	LogMessage("LAN server: client '" + client.playerName + "' ready, pawn="
		+ (pawn ? pawn->Name.ToString() : std::string("none"))
		+ " class=" + client.pawnClass);
}

UActor* LanServer::SpawnProxyPawn(Client& client, const NetActorState& state)
{
	if (!engine || !engine->Level || !engine->LevelInfo)
		return nullptr;

	UClass* pawnClass = nullptr;
	if (!client.pawnClass.empty())
		pawnClass = engine->packages->FindClass(client.pawnClass);
	if (!pawnClass && engine->GameInfo)
		pawnClass = engine->GameInfo->DefaultPlayerClass();
	if (!pawnClass)
	{
		std::string cls = engine->packages->GetIniValue("system", "URL", "Class");
		if (!cls.empty())
			pawnClass = engine->packages->FindClass(cls);
	}
	if (!pawnClass)
	{
		LogMessage("LAN server: could not resolve player pawn class '" + client.pawnClass + "'");
		return nullptr;
	}

	NameString tag = NameString("RemotePlayer" + std::to_string(client.clientId));
	UActor* owner = GetSpawnOwner();
	if (!owner)
		return nullptr;
	UActor* pawn = owner->Spawn(pawnClass, std::optional<UActor*>(nullptr), tag, state.loc, state.rot);
	if (!pawn)
	{
		LogMessage("LAN server: could not spawn proxy pawn for client '" + client.playerName + "'");
		return nullptr;
	}

	pawn->bNetProxy = true;
	pawn->Role() = ROLE_Authority;
	pawn->RemoteRole() = ROLE_SimulatedProxy;

	if (UPawn* p = UObject::TryCast<UPawn>(pawn))
	{
		UPlayerReplicationInfo* pri = p->PlayerReplicationInfo();
		if (!pri)
		{
			UClass* priCls = engine->packages->FindClass("Engine.PlayerReplicationInfo");
			if (priCls)
			{
				pri = UObject::Cast<UPlayerReplicationInfo>(engine->packages->GetTransientPackage()->NewObject(
					NameString("RemotePRI" + std::to_string(client.clientId)), priCls, ObjectFlags::Transient));
				p->PlayerReplicationInfo() = pri;
			}
		}
		if (pri)
		{
			pri->PlayerName() = client.playerName;
			pri->PlayerID() = (int)client.clientId;
		}
		if (state.health > 0)
			p->Health() = state.health;
	}

	if (actorNetIds.find(pawn) == actorNetIds.end())
	{
		actorNetIds[pawn] = client.ownNetId;
		netIdActors[client.ownNetId] = pawn;
	}

	ApplyClientState(client, state);
	return pawn;
}

void LanServer::HandlePlayerState(Client& client, const uint8_t* data, uint32_t size)
{
	if (!client.ready)
		return;
	NetReader r(data, size);
	NetActorState state;
	if (!ReadStateFields(r, state) || !r.ok)
		return;
	ApplyClientState(client, state);
}

void LanServer::ApplyClientState(Client& client, const NetActorState& state)
{
	UActor* pawn = client.proxyPawn;
	if (!pawn || pawn->bDeleteMe())
		return;

	const vec3 delta = pawn->Location() - state.loc;
	if (dot(delta, delta) > 0.0001f)
		HostMoveActor(pawn, state.loc);

	pawn->Rotation() = state.rot;
	pawn->Velocity() = state.vel;
	pawn->bHidden() = state.hidden;
	if (!state.anim.empty() || pawn->AnimSequence().ToString() != state.anim)
		pawn->AnimSequence() = NameString(state.anim);
	pawn->AnimFrame() = state.animFrame;
	pawn->AnimRate() = state.animRate;
}

void LanServer::SendSnapshots(float elapsed)
{
	(void)elapsed;
	if (!engine || !engine->Level)
		return;
	if (clients.empty())
		return;

	std::set<UActor*> alive;
	std::map<uint32_t, std::pair<UActor*, NetActorState>> snaps;
	std::set<uint32_t> aliveIds;

	for (UActor* a : engine->Level->Actors)
	{
		if (!a || a->bDeleteMe() || !IsReplicatedActor(a))
			continue;
		alive.insert(a);
		auto it = actorNetIds.find(a);
		uint32_t netId;
		if (it == actorNetIds.end())
		{
			netId = nextDynamicNetId++;
			actorNetIds[a] = netId;
			netIdActors[netId] = a;
		}
		else
		{
			netId = it->second;
		}
		aliveIds.insert(netId);
		snaps[netId] = std::make_pair(a, BuildActorState(a));
	}

	// Drop mappings for actors that have left the level.
	for (auto it = netIdActors.begin(); it != netIdActors.end(); )
	{
		if (alive.find(it->second) == alive.end())
		{
			auto ait = actorNetIds.find(it->second);
			if (ait != actorNetIds.end())
				actorNetIds.erase(ait);
			it = netIdActors.erase(it);
		}
		else
		{
			++it;
		}
	}

	for (Client& client : clients)
	{
		if (!client.connected || !client.ready)
			continue;

		NetWriter records;
		uint32_t count = 0;

		// Destroyed actors that this client knew about.
		for (auto it = client.known.begin(); it != client.known.end(); )
		{
			if (aliveIds.find(it->first) == aliveIds.end())
			{
				records.U32(it->first);
				records.U8(2); // destroy
				count++;
				it = client.known.erase(it);
			}
			else
			{
				++it;
			}
		}

		for (const auto& entry : snaps)
		{
			uint32_t netId = entry.first;
			UActor* actor = entry.second.first;
			const NetActorState& state = entry.second.second;
			auto kit = client.known.find(netId);
			bool spawn = (kit == client.known.end());
			if (!spawn && !StatesDiffer(kit->second, state))
				continue;

			records.U32(netId);
			records.U8(spawn ? 1 : 0);
			if (spawn)
			{
				records.Str(UObject::GetUClassFullName(actor).ToString());
				records.Str(actor->Name.ToString());
			}
			WriteStateFields(records, state);
			count++;

			if (spawn)
				client.known.emplace(netId, state);
			else
				kit->second = state;
		}

		if (count > 0)
		{
			NetWriter payload;
			payload.U32(count);
			payload.buf.insert(payload.buf.end(), records.buf.begin(), records.buf.end());
			QueueFrame(client, MSG_SNAPSHOT, payload);
		}
	}
}

void LanServer::RemoveClient(size_t index)
{
	if (index >= clients.size())
		return;
	Client& c = clients[index];
	if (c.sock != -1)
		CloseNetSocket((NetSocket)c.sock);
	c.sock = -1;
	if (c.proxyPawn && !c.proxyPawn->bDeleteMe())
	{
		actorNetIds.erase(c.proxyPawn);
		netIdActors.erase(c.ownNetId);
		c.proxyPawn->Destroy();
	}
	LogMessage("LAN server: client '" + c.playerName + "' disconnected");
	clients.erase(clients.begin() + index);
}

// ---------------------------------------------------------------------------
// LanClient

LanClient::~LanClient()
{
	Disconnect();
}

void LanClient::CloseSocket()
{
	if (sock != InvalidSocket)
	{
		CloseNetSocket((NetSocket)sock);
		sock = -1;
	}
}

bool LanClient::Connect(const std::string& host, int port, const std::string& name)
{
	Disconnect();
	hostName = host;
	hostPort = (port > 0 && port <= 65535) ? port : 7777;
	playerName = name.empty() ? std::string("Player") : name;
	lastError.clear();
	pendingMap.clear();
	ownNetId = 0;
	localPawn = nullptr;
	firstSnapshotApplied = false;

	sockaddr_in addr;
	if (!ResolveIPv4(hostName, hostPort, addr))
	{
		lastError = "cannot resolve host " + hostName;
		LogMessage("LAN client: " + lastError);
		state = State::Disconnected;
		return false;
	}

	NetSocket s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == InvalidSocket)
	{
		lastError = "cannot create socket";
		LogMessage("LAN client: " + lastError);
		state = State::Disconnected;
		return false;
	}
	SetNonBlocking(s);

	int result = connect(s, (sockaddr*)&addr, sizeof(addr));
	if (result == 0)
	{
		sock = (int)s;
		SetNoDelay(s);
		state = State::Handshaking;
		LogMessage("LAN client: connected to " + hostName + ":" + std::to_string(hostPort));
		SendHello();
		Flush();
		return true;
	}
	if (!WouldBlock())
	{
		int err = errno;
		CloseNetSocket(s);
		lastError = "connect failed to " + hostName + ":" + std::to_string(hostPort);
		LogMessage("LAN client: " + lastError + " (errno " + std::to_string(err) + ")");
		state = State::Disconnected;
		return false;
	}

	sock = (int)s;
	state = State::Connecting;
	LogMessage("LAN client: connecting to " + hostName + ":" + std::to_string(hostPort));
	return true;
}

bool LanClient::CheckConnect()
{
	if (sock == InvalidSocket)
		return false;

	fd_set writefds;
	FD_ZERO(&writefds);
	FD_SET((NetSocket)sock, &writefds);
	timeval tv = { 0, 0 };
	int result = select(sock + 1, nullptr, &writefds, nullptr, &tv);
	if (result <= 0 || !FD_ISSET((NetSocket)sock, &writefds))
		return false;

	int error = 0;
#ifdef WIN32
	int len = sizeof(error);
#else
	socklen_t len = sizeof(error);
#endif
	getsockopt((NetSocket)sock, SOL_SOCKET, SO_ERROR, (char*)&error, &len);
	if (error != 0)
	{
		lastError = "connection failed";
		LogMessage("LAN client: connection to " + hostName + ":" + std::to_string(hostPort) + " failed (errno " + std::to_string(error) + ")");
		Disconnect();
		return false;
	}

	SetNoDelay((NetSocket)sock);
	state = State::Handshaking;
	LogMessage("LAN client: connected to " + hostName + ":" + std::to_string(hostPort));
	SendHello();
	return true;
}

void LanClient::Disconnect()
{
	CloseSocket();
	state = State::Disconnected;
	recvBuf.clear();
	sendBuf.clear();
	sendOffset = 0;
	pendingMap.clear();
}

void LanClient::QueueFrame(uint8_t type, NetWriter& writer)
{
	WriteFrame(sendBuf, type, writer.buf);
}

void LanClient::Flush()
{
	if (sock == InvalidSocket)
		return;
	if (!FlushSendQueue((NetSocket)sock, sendBuf, sendOffset))
	{
		if (state != State::Disconnected)
		{
			lastError = "connection lost";
			LogMessage("LAN client: connection lost");
			Disconnect();
		}
	}
}

void LanClient::SendHello()
{
	NetWriter w;
	w.U32(PROTOCOL_VERSION);
	w.Str(playerName);
	QueueFrame(MSG_HELLO, w);
}

void LanClient::SendReady()
{
	NetWriter w;
	localPawnClass = localPawn ? UObject::GetUClassFullName(localPawn).ToString() : std::string();
	w.Str(localPawnClass);
	NetActorState s = BuildActorState(localPawn);
	WriteStateFields(w, s);
	QueueFrame(MSG_READY, w);
	Flush();
	LogMessage("LAN client: ready on map " + (engine && engine->LevelInfo ? engine->LevelInfo->URL.Map : std::string())
		+ ", pawn=" + (localPawn ? localPawn->Name.ToString() : std::string("none"))
		+ " class=" + localPawnClass);
}

void LanClient::Tick(float elapsed)
{
	if (state == State::Disconnected)
		return;

	if (state == State::Connecting)
	{
		if (!CheckConnect())
		{
			// Still connecting or connection failed inside CheckConnect.
			if (state == State::Connecting)
				return;
			return;
		}
		Flush();
	}

	ReadSocket();

	if (state == State::Active)
	{
		stateTimer += elapsed;
		if (stateTimer >= 0.05f)
		{
			stateTimer = 0.0f;
			SendPlayerState(elapsed);
		}
	}

	Flush();
}

void LanClient::SendPlayerState(float elapsed)
{
	(void)elapsed;
	if (!engine || !engine->viewport)
		return;
	UActor* pawn = localPawn;
	if (!pawn || pawn->bDeleteMe())
	{
		pawn = engine->viewport->Actor();
		localPawn = pawn;
	}
	if (!pawn)
		return;
	NetWriter w;
	NetActorState s = BuildActorState(pawn);
	WriteStateFields(w, s);
	QueueFrame(MSG_PLAYER_STATE, w);
}

void LanClient::ReadSocket()
{
	if (sock == InvalidSocket)
		return;

	char buf[4096];
	for (;;)
	{
		int n = (int)recv((NetSocket)sock, buf, sizeof(buf), 0);
		if (n > 0)
		{
			recvBuf.insert(recvBuf.end(), buf, buf + n);
			if (recvBuf.size() > 8 * 1024 * 1024)
			{
				lastError = "receive buffer overflow";
				Disconnect();
				return;
			}
			continue;
		}
		if (n == 0)
		{
			lastError = "server closed connection";
			LogMessage("LAN client: " + lastError);
			Disconnect();
			return;
		}
		if (WouldBlock())
			break;
		lastError = "receive failed";
		LogMessage("LAN client: " + lastError);
		Disconnect();
		return;
	}

	size_t offset = 0;
	while (recvBuf.size() - offset >= 5)
	{
		const uint8_t* p = recvBuf.data() + offset;
		uint8_t type = p[0];
		uint32_t len = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24);
		if (len > MAX_PAYLOAD)
		{
			lastError = "invalid packet";
			Disconnect();
			return;
		}
		if (recvBuf.size() - offset < 5 + (size_t)len)
			break;
		ProcessFrame(type, p + 5, len);
		offset += 5 + (size_t)len;
		if (state == State::Disconnected)
			return;
	}
	if (offset > 0)
		recvBuf.erase(recvBuf.begin(), recvBuf.begin() + offset);
}

void LanClient::ProcessFrame(uint8_t type, const uint8_t* data, uint32_t size)
{
	switch (type)
	{
	case MSG_WELCOME:
		HandleWelcome(data, size);
		break;
	case MSG_SNAPSHOT:
		if (state == State::Active)
			HandleSnapshot(data, size);
		break;
	case MSG_REJECT:
		HandleReject(data, size);
		break;
	default:
		break;
	}
}

void LanClient::HandleReject(const uint8_t* data, uint32_t size)
{
	NetReader r(data, size);
	std::string reason = r.Str();
	lastError = reason.empty() ? std::string("server rejected connection") : reason;
	LogMessage("LAN client: rejected: " + lastError);
	Disconnect();
}

void LanClient::HandleWelcome(const uint8_t* data, uint32_t size)
{
	NetReader r(data, size);
	uint32_t version = r.U32();
	std::string map = r.Str();
	uint32_t clientId = r.U32();
	uint32_t netId = r.U32();
	if (!r.ok)
		return;
	if (version != PROTOCOL_VERSION)
	{
		lastError = "protocol version mismatch";
		LogMessage("LAN client: " + lastError);
		Disconnect();
		return;
	}
	ownNetId = netId;
	pendingMap = map;
	state = State::WaitingMap;
	LogMessage("LAN client: welcome from " + hostName + ":" + std::to_string(hostPort)
		+ ", client id " + std::to_string(clientId) + ", own netId " + std::to_string(ownNetId)
		+ ", map " + map);
}

std::string LanClient::TakePendingMap()
{
	std::string map = pendingMap;
	pendingMap.clear();
	return map;
}

void LanClient::OnMapLoaded()
{
	if (!engine || !engine->viewport)
		return;
	localPawn = engine->viewport->Actor();
	netActors.clear();
	mappedActors.clear();
	suppressedActors.clear();
	firstSnapshotApplied = false;
	snapshotCounter = 0;
	if (localPawn)
	{
		netActors[ownNetId] = localPawn;
		mappedActors.insert(localPawn);
	}
	stateTimer = 1.0f;
	state = State::Active;
	SendReady();
}

void LanClient::HandleSnapshot(const uint8_t* data, uint32_t size)
{
	NetReader r(data, size);
	uint32_t count = r.U32();
	if (!r.ok)
		return;

	uint32_t applied = 0;
	for (uint32_t i = 0; i < count && r.ok; i++)
	{
		uint32_t netId = r.U32();
		uint8_t recFlags = r.U8();
		if (!r.ok)
			break;

		if (recFlags & 2)
		{
			// Destroyed actor.
			if (netId != ownNetId)
			{
				auto it = netActors.find(netId);
				if (it != netActors.end())
				{
					UActor* a = it->second;
					netActors.erase(it);
					mappedActors.erase(a);
					if (a && !a->bDeleteMe())
						a->Destroy();
				}
			}
			continue;
		}

		bool spawn = (recFlags & 1) != 0;
		std::string className, actorName;
		if (spawn)
		{
			className = r.Str();
			actorName = r.Str();
		}
		NetActorState state;
		if (!ReadStateFields(r, state) || !r.ok)
			break;

		ApplySnapshotRecord(netId, spawn, className, actorName, state);
		applied++;
	}

	snapshotCounter++;
	if (!firstSnapshotApplied && applied > 0)
	{
		firstSnapshotApplied = true;
		SuppressUnmappedLocalActors();
	}
}

void LanClient::ApplySnapshotRecord(uint32_t netId, bool spawn, const std::string& className,
	const std::string& actorName, const NetActorState& state)
{
	UActor* actor = nullptr;
	auto it = netActors.find(netId);
	if (it != netActors.end())
	{
		actor = it->second;
		if (!actor || actor->bDeleteMe())
		{
			mappedActors.erase(actor);
			netActors.erase(it);
			actor = nullptr;
		}
	}

	const bool ownPawn = (netId == ownNetId);
	if (!actor)
	{
		if (ownPawn)
		{
			if (!localPawn && engine && engine->viewport)
				localPawn = engine->viewport->Actor();
			actor = localPawn;
			if (actor)
			{
				netActors[netId] = actor;
				mappedActors.insert(actor);
			}
		}
		else if (spawn)
		{
			actor = FindMatch(className, actorName);
			if (!actor)
				actor = SpawnProxy(className, actorName, state);
			if (actor)
			{
				netActors[netId] = actor;
				mappedActors.insert(actor);
				if (actor != localPawn)
				{
					actor->bNetProxy = true;
					actor->Role() = ROLE_SimulatedProxy;
					actor->RemoteRole() = ROLE_Authority;
				}
			}
		}
	}

	if (!actor)
		return;

	ApplyState(actor, state, ownPawn);
}

UActor* LanClient::FindMatch(const std::string& className, const std::string& actorName)
{
	if (!engine || !engine->Level)
		return nullptr;
	for (UActor* a : engine->Level->Actors)
	{
		if (!a || a->bDeleteMe())
			continue;
		if (a == localPawn || a == engine->LevelInfo || a == engine->GameInfo)
			continue;
		if (mappedActors.count(a) || suppressedActors.count(a))
			continue;
		if (a->Name.ToString() != actorName)
			continue;
		if (UObject::GetUClassFullName(a).ToString() != className)
			continue;
		return a;
	}
	return nullptr;
}

UActor* LanClient::SpawnProxy(const std::string& className, const std::string& actorName, const NetActorState& state)
{
	if (!engine || !engine->packages)
		return nullptr;
	UClass* cls = engine->packages->FindClass(className);
	if (!cls)
	{
		LogMessage("LAN client: unknown actor class '" + className + "'");
		return nullptr;
	}
	UActor* owner = GetSpawnOwner();
	if (!owner)
		return nullptr;
	UActor* actor = owner->Spawn(cls, std::optional<UActor*>(nullptr),
		NameString(actorName), state.loc, state.rot);
	if (!actor)
		LogMessage("LAN client: failed to spawn proxy '" + className + "' " + actorName);
	return actor;
}

void LanClient::ApplyState(UActor* actor, const NetActorState& state, bool ownPawn)
{
	if (!actor)
		return;

	if (ownPawn)
	{
		// The client owns its own movement. Only take host-authoritative
		// health changes for the local player pawn.
		if (state.pawn)
		{
			if (UPawn* p = UObject::TryCast<UPawn>(actor))
			{
				if (p->Health() != state.health)
					p->Health() = state.health;
			}
		}
		return;
	}

	const vec3 delta = actor->Location() - state.loc;
	if (dot(delta, delta) > 0.0001f)
		MoveActorDirect(actor, state.loc);

	actor->Rotation() = state.rot;
	actor->Velocity() = state.vel;
	actor->DrawScale() = state.drawScale;
	actor->Physics() = state.physics;
	actor->bHidden() = state.hidden;

	if (!state.anim.empty() || actor->AnimSequence().ToString() != state.anim)
		actor->AnimSequence() = NameString(state.anim);
	actor->AnimFrame() = state.animFrame;
	actor->AnimRate() = state.animRate;

	if (state.pawn)
	{
		if (UPawn* p = UObject::TryCast<UPawn>(actor))
			p->Health() = state.health;
	}
}

void LanClient::SuppressUnmappedLocalActors()
{
	if (!engine || !engine->Level)
		return;
	for (UActor* a : engine->Level->Actors)
	{
		if (!a || a->bDeleteMe())
			continue;
		if (a == engine->LevelInfo || a == engine->GameInfo)
			continue;
		if (localPawn && (a == localPawn || a->Owner() == localPawn))
			continue;
		if (mappedActors.count(a) || suppressedActors.count(a))
			continue;
		if (!IsReplicatedActor(a))
			continue;

		// Local-only actor created by this client's own map startup. The host
		// copy is authoritative, so hide and freeze this duplicate.
		a->bNetProxy = true;
		a->bHidden() = true;
		a->bCollideActors() = false;
		a->bBlockActors() = false;
		a->bBlockPlayers() = false;
		if (a->XLevel())
			a->XLevel()->Collision.RemoveFromCollision(a);
		a->Velocity() = vec3(0.0f);
		a->Physics() = PHYS_None;
		suppressedActors.insert(a);
	}
}

bool LanClient::IsProxyActor(UActor* actor)
{
	if (!actor)
		return false;
	if (localPawn && actor == localPawn)
		return false;
	return mappedActors.count(actor) > 0 || suppressedActors.count(actor) > 0;
}

bool LanClient::ShouldSkipActorTick(UActor* actor)
{
	if (state != State::Active && state != State::WaitingMap)
		return false;
	if (!engine || !actor)
		return false;
	if (engine->LevelInfo && actor == engine->LevelInfo)
		return false;
	if (engine->GameInfo && actor == engine->GameInfo)
		return false;

	UActor* local = (engine->viewport ? engine->viewport->Actor() : nullptr);
	if (!local)
		return false;
	if (actor == local)
		return false;
	if (actor->Owner() == local)
		return false;
	if (UPawn* p = UObject::TryCast<UPawn>(local))
	{
		if ((UActor*)p->Weapon() == actor || (UActor*)p->SelectedItem() == actor)
			return false;
	}

	const std::string cls = UObject::GetUClassFullName(actor).ToString();
	if (cls.find(".HUD") != std::string::npos)
		return false;

	// While the host map is loading or before the first snapshot, freeze the
	// world. After that, only host-owned actors are frozen; effects spawned by
	// the local client (weapon fire, local projectiles) still tick locally.
	if (state == State::WaitingMap || !firstSnapshotApplied)
		return true;

	return IsProxyActor(actor);
}
