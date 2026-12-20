#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "Math/vec.h"
#include "Math/rotator.h"

class UActor;
class NetWriter;

struct NetActorState
{
	bool pawn = false;
	bool hidden = false;
	vec3 loc = vec3(0.0f);
	Rotator rot = Rotator(0, 0, 0);
	vec3 vel = vec3(0.0f);
	float drawScale = 1.0f;
	uint8_t physics = 0;
	std::string anim;
	float animFrame = 0.0f;
	float animRate = 0.0f;
	int32_t health = 0;
};

// Local LAN game replication for the Android port.
//
// Both the host and the joining client run this same engine. The host runs
// the authoritative game simulation and sends actor snapshots to the client.
// The client loads the same map, applies the snapshots to its local copy of
// the world and sends its own player pawn state back to the host.
//
// The transport is a small length-prefixed TCP protocol on the game port
// (default 7777), separate from the UDP LAN discovery responder in
// LanDiscovery. It is intentionally independent from the UE1 TcpNetDriver
// wire format.
class LanServer
{
public:
	LanServer() = default;
	~LanServer();

	bool Start(int port);
	void Stop();
	void Tick(float elapsed);

	bool IsRunning() const { return listenSocket != -1; }
	int Port = 7777;

private:
	struct Client
	{
		int sock = -1;
		bool connected = true;
		bool ready = false;
		uint32_t clientId = 0;
		uint32_t ownNetId = 0;
		std::string playerName;
		std::string pawnClass;
		UActor* proxyPawn = nullptr;
		std::vector<uint8_t> recvBuf;
		std::vector<uint8_t> sendBuf;
		size_t sendOffset = 0;
		std::map<uint32_t, NetActorState> known;
		double lastHeard = 0.0;
	};

	void AcceptClients();
	void ReadClient(Client& client);
	void ProcessFrame(Client& client, uint8_t type, const uint8_t* data, uint32_t size);
	void FlushClient(Client& client);
	void QueueFrame(Client& client, uint8_t type, NetWriter& writer);
	void SendWelcome(Client& client);
	void SendReject(Client& client, const std::string& reason);
	void HandleHello(Client& client, const uint8_t* data, uint32_t size);
	void HandleReady(Client& client, const uint8_t* data, uint32_t size);
	void HandlePlayerState(Client& client, const uint8_t* data, uint32_t size);
	UActor* SpawnProxyPawn(Client& client, const NetActorState& state);
	void ApplyClientState(Client& client, const NetActorState& state);
	void SendSnapshots(float elapsed);
	void RemoveClient(size_t index);

	int listenSocket = -1;
	uint32_t nextClientId = 1;
	uint32_t nextDynamicNetId = 1000000;
	std::vector<Client> clients;
	std::map<UActor*, uint32_t> actorNetIds;
	std::map<uint32_t, UActor*> netIdActors;
	float snapshotTimer = 0.0f;
	double startTime = 0.0;
};

class LanClient
{
public:
	LanClient() = default;
	~LanClient();

	bool Connect(const std::string& host, int port, const std::string& playerName);
	void Disconnect();
	void Tick(float elapsed);

	bool IsConnecting() const { return state == State::Connecting || state == State::Handshaking; }
	bool IsActive() const { return state == State::Active; }
	bool IsDisconnected() const { return state == State::Disconnected; }
	bool IsWaitingForMap() const { return state == State::WaitingMap; }
	bool HasPendingMap() const { return !pendingMap.empty(); }
	std::string TakePendingMap();
	void OnMapLoaded();

	// True for actors whose simulation is owned by the host, not by this client.
	bool ShouldSkipActorTick(UActor* actor);
	bool IsProxyActor(UActor* actor);

	uint32_t OwnNetId() const { return ownNetId; }
	const std::string& LastError() const { return lastError; }

private:
	enum class State
	{
		Disconnected,
		Connecting,
		Handshaking,
		WaitingMap,
		Active
	};

	void CloseSocket();
	void QueueFrame(uint8_t type, NetWriter& writer);
	void Flush();
	bool CheckConnect();
	void ReadSocket();
	void ProcessFrame(uint8_t type, const uint8_t* data, uint32_t size);
	void HandleWelcome(const uint8_t* data, uint32_t size);
	void HandleSnapshot(const uint8_t* data, uint32_t size);
	void HandleReject(const uint8_t* data, uint32_t size);
	void SendHello();
	void SendReady();
	void SendPlayerState(float elapsed);
	void ApplySnapshotRecord(uint32_t netId, bool spawn, const std::string& className,
		const std::string& actorName, const NetActorState& state);
	UActor* FindMatch(const std::string& className, const std::string& actorName);
	UActor* SpawnProxy(const std::string& className, const std::string& actorName, const NetActorState& state);
	void ApplyState(UActor* actor, const NetActorState& state, bool ownPawn);
	void SuppressUnmappedLocalActors();

	int sock = -1;
	State state = State::Disconnected;
	std::string hostName;
	int hostPort = 7777;
	std::string playerName = "Player";
	std::string lastError;
	std::string pendingMap;
	uint32_t ownNetId = 0;
	UActor* localPawn = nullptr;
	std::string localPawnClass;
	std::vector<uint8_t> recvBuf;
	std::vector<uint8_t> sendBuf;
	size_t sendOffset = 0;
	float stateTimer = 0.0f;
	bool firstSnapshotApplied = false;
	uint32_t snapshotCounter = 0;
	std::map<uint32_t, UActor*> netActors;
	std::set<UActor*> mappedActors;
	std::set<UActor*> suppressedActors;
};
