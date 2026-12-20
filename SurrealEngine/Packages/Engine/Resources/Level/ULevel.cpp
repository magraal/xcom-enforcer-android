
#include "Precomp.h"
#include "ULevel.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Actors/Pawn/UPlayerPawn.h"
#include "Packages/Engine/Actors/NavigationPoint/UNavigationPoint.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include "Packages/Engine/UViewport.h"
#include "Engine.h"
#include "LanNet.h"
#include <cstdlib>
#include <string>
#include "VM/ScriptCall.h"
#include "Packages/Core/UClass.h"
#include <sstream>
#include <map>

ULevel::ULevel(NameString name, UClass* base, ObjectFlags flags) : ULevelBase(name, base, flags)
{
}

void ULevel::SetOwner(ULevelInfo* owner)
{
	Collision.SetLevel(owner, this);
	Light.SetLevel(this);
}

void ULevel::Load(ObjectStream* stream)
{
	ULevelBase::Load(stream);

	// Log raw spawn locations of actors (especially PlayerStart) for debugging.
	for (size_t i = 0; i < Actors.size(); i++)
	{
		UActor* a = Actors[i];
		if (!a)
			continue;
		std::string cls = UObject::GetUClassFullName(a).ToString();
		if (cls.find("PlayerStart") != std::string::npos || cls.find("Boss") != std::string::npos || cls.find("Reaper") != std::string::npos || cls.find("CreatureFactory") != std::string::npos)
		{
			std::ostringstream _ps;
			_ps << "LevelActor: idx=" << i << " class=" << cls << " name=" << a->Name.ToString()
			    << " loc=" << a->Location().x << "," << a->Location().y << "," << a->Location().z
			    << " rot=" << a->Rotation().Yaw << "," << a->Rotation().Pitch << "," << a->Rotation().Roll;
			LogMessage(_ps.str());
		}
	}

	Model = stream->ReadObject<UModel>();

	if (Model)
		Model->LoadNow();

	int count = stream->ReadIndex();
	for (int i = 0; i < count; i++)
	{
		LevelReachSpec spec;
		spec.distance = stream->ReadInt32();
		spec.startActor = stream->ReadObject<UNavigationPoint>();
		spec.endActor = stream->ReadObject<UNavigationPoint>();
		spec.collisionRadius = stream->ReadInt32();
		spec.collisionHeight = stream->ReadInt32();
		spec.reachFlags = stream->ReadInt32();
		spec.bPruned = stream->ReadInt8();
		ReachSpecs.push_back(spec);
	}

	// Audit log of the loaded map geometry and collision data. This makes it
	// possible to confirm on device that the .xcm model and BSP hulls were read
	// correctly, and to spot broken collision bounds or hull plane references.
	if (Model)
	{
		int cbNodes = 0;
		int badCb = 0;
		int badPlane = 0;
		int badBBox = 0;
		for (const BspNode& node : Model->Nodes)
		{
			if (node.CollisionBound < 0)
				continue;
			cbNodes++;
			if ((size_t)node.CollisionBound >= Model->LeafHulls.size())
			{
				badCb++;
				continue;
			}
			const int32_t* hull = &Model->LeafHulls[node.CollisionBound];
			int count = 0;
			while ((size_t)(node.CollisionBound + count) < Model->LeafHulls.size() && hull[count] >= 0)
				count++;
			if ((size_t)(node.CollisionBound + count) >= Model->LeafHulls.size())
			{
				badCb++;
				continue;
			}
			for (int i = 0; i < count; i++)
			{
				int idx = hull[i] & 0x3fffffff;
				if ((size_t)idx >= Model->Nodes.size())
					badPlane++;
			}
			if ((size_t)(node.CollisionBound + count + 7) <= Model->LeafHulls.size())
			{
				const vec3* bbox = (const vec3*)(&hull[count + 1]);
				if (bbox[0].x > bbox[1].x || bbox[0].y > bbox[1].y || bbox[0].z > bbox[1].z)
					badBBox++;
			}
		}

		// Actor property access is unsafe here: actors may still be delay-loaded,
		// so only audit the model geometry and BSP hulls during ULevel::Load.
		std::ostringstream ss;
		ss << "MapLoad: level=" << Name.ToString()
		   << " model=" << Model->Name.ToString()
		   << " actors=" << Actors.size()
		   << " vectors=" << Model->Vectors.size()
		   << " points=" << Model->Points.size()
		   << " nodes=" << Model->Nodes.size()
		   << " surfs=" << Model->Surfaces.size()
		   << " verts=" << Model->Vertices.size()
		   << " collisionNodes=" << cbNodes
		   << " leafHulls=" << Model->LeafHulls.size()
		   << " leaves=" << Model->Leaves.size()
		   << " bounds=" << Model->Bounds.size()
		   << " rootOutside=" << Model->RootOutside
		   << " linked=" << Model->Linked
		   << " badCb=" << badCb
		   << " badPlane=" << badPlane
		   << " badBBox=" << badBBox;
		LogMessage(ss.str());
	}
}

void ULevel::Save(PackageStreamWriter* stream)
{
	ULevelBase::Save(stream);
	stream->WriteObject(Model);
	stream->WriteIndex((int)ReachSpecs.size());
	for (const LevelReachSpec& spec : ReachSpecs)
	{
		stream->WriteInt32(spec.distance);
		stream->WriteObject(spec.startActor);
		stream->WriteObject(spec.endActor);
		stream->WriteInt32(spec.collisionRadius);
		stream->WriteInt32(spec.collisionHeight);
		stream->WriteInt32(spec.reachFlags);
		stream->WriteInt8(spec.bPruned);
	}
}

void ULevel::TickActor(float elapsed, UActor* actor)
{
	if (!actor)
		return;

	if (engine && engine->lanClient && engine->lanClient->ShouldSkipActorTick(actor))
		return;

	// Already ticked this?
	if (actor->bTicked() == ticked)
		return;

	// Mark actor as ticked
	actor->bTicked() = ticked;

	// If we have an owner, tick it first
	if (!actor->bDeleteMe() && actor->Owner())
	{
		TickActor(elapsed, actor->Owner());
	}

	// Is the actor deleted?
	if (actor->bDeleteMe())
		return;

	// Tick the actor for this turn
	actor->Tick(elapsed);

	// Destroy the actor if its time
	if (actor->Role() >= ROLE_SimulatedProxy && actor->LifeSpan() != 0.0f)
	{
		actor->LifeSpan() = std::max(actor->LifeSpan() - elapsed, 0.0f);
		if (actor->LifeSpan() == 0.0f)
		{
			CallEvent(actor, EventName::Expired);
			actor->Destroy();
		}
	}
}

static bool OptimizeEnabled()
{
	static int cached = -1;
	if (cached == -1)
	{
		const char* v = std::getenv("SE_OPTIMIZE");
		if (v == nullptr)
			cached = 1; // on by default
		else
		{
			std::string s(v);
			cached = (s == "0" || s == "false" || s == "False" || s == "off" || s == "Off") ? 0 : 1;
		}
	}
	return cached == 1;
}

void ULevel::Tick(float elapsed, bool gamePaused)
{
	const bool optimize = OptimizeEnabled();
	vec3 playerLoc(0.0f, 0.0f, 0.0f);
	bool hasPlayer = false;
	UActor* playerActor = nullptr;
	if (engine && engine->viewport && engine->viewport->Actor())
	{
		playerActor = engine->viewport->Actor();
		playerLoc = playerActor->Location();
		hasPlayer = true;
	}
	// Distance tuning: skip ticks only for actors far enough away that the
	// player cannot see or interact with them. Kept fairly large so gameplay
	// (spawning, approaching monsters) is not broken by over-aggressive culling.
	const float OPT_DIST = 5000.0f;
	const float OPT_DIST2 = OPT_DIST * OPT_DIST;
	// Carcasses are dead remains; clean them up a bit closer to free memory.
	const float CARCASS_DIST = 3000.0f;
	const float CARCASS_DIST2 = CARCASS_DIST * CARCASS_DIST;

	if (gamePaused)
	{
		for (size_t i = 0; i < Actors.size(); i++)
		{
			if (auto playerPawn = UObject::TryCast<UPlayerPawn>(Actors[i]))
				playerPawn->PausedInput(elapsed);
			else if (Actors[i] && Actors[i]->bAlwaysTick()) // Should this happen?
				TickActor(elapsed, Actors[i]);
		}
	}
	else if (engine->LevelInfo->bPlayersOnly())
	{
		for (size_t i = 0; i < Actors.size(); i++)
		{
			if (UObject::TryCast<UPlayerPawn>(Actors[i]) || (Actors[i] && Actors[i]->bAlwaysTick()))
				TickActor(elapsed, Actors[i]);
		}
	}
	else
	{
		for (size_t i = 0; i < Actors.size(); i++)
		{
			UActor* a = Actors[i];
			if (!a)
				continue;

			// Optimization: keep distant monsters in the level (so they do not
			// disappear) but skip their per-frame tick. Killed/carcass actors
			// far from the player are destroyed to free their cache.
			if (optimize && hasPlayer && a != playerActor)
			{
				const float d2 = dist_squared(a->Location(), playerLoc);
				const bool farAway = d2 > OPT_DIST2;
				const bool farCarcass = d2 > CARCASS_DIST2;
				// Class name of this actor, used to keep gameplay-critical actors
				// (triggers, pickups, spawners) ticking even if they happen to be
				// Pawns (e.g. FlyingSpawner).
				const std::string clsName = UObject::GetUClassFullName(a).ToString();
				const bool isGameplayCritical =
					clsName.find("Trigger") != std::string::npos ||
					clsName.find("Pickup") != std::string::npos ||
					clsName.find("Inventory") != std::string::npos ||
					clsName.find("Spawner") != std::string::npos ||
					clsName.find("Factory") != std::string::npos ||
					clsName.find("NavigationPoint") != std::string::npos;
				if (farCarcass && (a->IsA("Carcass") || a->IsA("Gib") || a->IsA("CarcassFragment")))
				{
					a->Destroy();
					continue;
				}
				// Only skip distant Pawn ticks. Never skip triggers, pickups or
				// spawners (even if they derive from Pawn, e.g. FlyingSpawner).
				// Player pawns are already excluded above.
				if (farAway && a->IsA("Pawn") && !a->bAlwaysTick() && !isGameplayCritical)
				{
					// Mark as processed this frame so it is not ticked later,
					// but keep the actor in the level so it stays visible.
					a->bTicked() = ticked;
					continue;
				}
			}

			TickActor(elapsed, a);
		}
	}

	Array<UActor*> newActorList;
	newActorList.reserve(Actors.size());
	for (UActor* actor : Actors)
	{
		if (actor && !actor->bDeleteMe())
		{
			actor->Index = (int)newActorList.size();
			newActorList.push_back(actor);
		}
	}
	Actors.swap(newActorList);

	ticked = !ticked;
}
