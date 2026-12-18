
#include "Precomp.h"
#include "ULevel.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Actors/Pawn/UPlayerPawn.h"
#include "Packages/Engine/Actors/NavigationPoint/UNavigationPoint.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include "Engine.h"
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

void ULevel::Tick(float elapsed, bool gamePaused)
{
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
			if (Actors[i])
				TickActor(elapsed, Actors[i]);
		}
	}

	Array<UActor*> newActorList;
	newActorList.reserve(Actors.size());
	for (UActor* actor : Actors)
	{
		if (actor)
		{
			actor->Index = (int)newActorList.size();
			newActorList.push_back(actor);
		}
	}
	Actors.swap(newActorList);

	ticked = !ticked;
}
