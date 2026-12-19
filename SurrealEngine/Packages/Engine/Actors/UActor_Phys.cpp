
#include "Precomp.h"
#include "Packages/Core/UClass.h"
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include "UActor.h"
#include "VM/ScriptCall.h"
#include "Engine.h"
#include "Packages/Engine/Actors/UProjectile.h"
#include "Packages/Engine/Actors/Pawn/UPlayerPawn.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Resources/Level/ULevel.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include <sstream>
#include <chrono>
#include <algorithm>

// Returns true only when an actor may physically stop movement. Pickups, effects,
bool GLogCollisionBlocks = false;

// Player movement/collision logging is only compiled in debug builds so release
// builds stay quiet. NPC logging stays controlled by the "collisionlog" command.
#if defined(NDEBUG)
#define XCOM_DEBUG_COLLISION_LOG 0
#else
#define XCOM_DEBUG_COLLISION_LOG 1
#endif
std::string GLastMoveBlockInfo;

// True for the player pawn. Player movement blocks are always logged so an
// invisible barrier shows up in logcat without a console command.
static bool IsPlayerActor(UActor* actor)
{
	return UObject::TryCast<UPlayerPawn>(actor) != nullptr;
}

// Floor and ceiling contact is normal walking, not a barrier. Skip those so
// the movement log only shows walls, actors and real obstacles.
static bool IsBlockingMoveDelta(const vec3& delta, const vec3& normal)
{
	if (delta.z <= 0.001f && normal.z > 0.7f)
		return false;
	if (delta.z >= -0.001f && normal.z < -0.7f)
		return false;
	return true;
}

void UActor::TickPhysics(float elapsed)
{
	for (float timeLeft = elapsed; timeLeft > 0.0f && !bDeleteMe(); timeLeft -= 0.02f)
	{
		float physTimeElapsed = std::min(timeLeft, 0.02f);
		int mode = Physics();
		if (mode != PHYS_None)
		{
			switch (mode)
			{
			case PHYS_Walking: TickWalking(physTimeElapsed); break;
			case PHYS_Falling: TickFalling(physTimeElapsed); break;
			case PHYS_Swimming: TickSwimming(physTimeElapsed); break;
			case PHYS_Flying: TickFlying(physTimeElapsed); break;
			case PHYS_Rotating: break;
			case PHYS_Projectile: TickProjectile(physTimeElapsed); break;
			case PHYS_Rolling: TickRolling(physTimeElapsed); break;
			case PHYS_Interpolating: TickInterpolating(physTimeElapsed); break;
			case PHYS_MovingBrush: TickMovingBrush(physTimeElapsed); break;
			case PHYS_Spider: TickSpider(physTimeElapsed); break;
			case PHYS_Trailer: TickTrailer(physTimeElapsed); break;
			}
			TickRotating(physTimeElapsed); // Rotation logic applies to multiple physics modes and not just PHYS_Rotating
		}

		CheckPendingTouch();
	}
}

void UActor::SetPhysics(uint8_t newPhysics)
{
	Physics() = newPhysics;
	LadderMode = false;
}

void UActor::SetCollision(bool newColActors, bool newBlockActors, bool newBlockPlayers)
{
	XLevel()->Collision.RemoveFromCollision(this);
	bCollideActors() = newColActors;
	bBlockActors() = newBlockActors;
	bBlockPlayers() = newBlockPlayers;
	XLevel()->Collision.AddToCollision(this);
}

bool UActor::SetLocation(const vec3& newLocation)
{
	auto result = CheckLocation(newLocation, CollisionRadius(), CollisionHeight(), bCollideWorld() || bCollideWhenPlacing());
	if (!result.first)
		return false;

	XLevel()->Collision.RemoveFromCollision(this);
	Location() = result.second;
	XLevel()->Collision.AddToCollision(this);

	if (Level()->bBegunPlay())
	{
		// Send touch notifications for anything at the new location
		for (UActor* actor : XLevel()->Collision.CollidingActors(Location(), CollisionHeight(), CollisionRadius()))
		{
			if (actor != this && !actor->IsBasedOn(this) && !IsBasedOn(actor) && bCollideActors() && actor->bCollideActors())
			{
				Touch(actor);
			}
		}

		// Untouch everything we aren't overlapping anymore
		if (engine->LaunchInfo.IsUnrealTournament_469())
		{
			for (const auto actor : Touching_UT469())
			{
				if (actor && !IsOverlapping(actor))
					UnTouch(actor);
			}
		}
		else
		{
			for (const auto actor : Touching())
			{
				if (actor && !IsOverlapping(actor))
					UnTouch(actor);
			}
		}
	}

	return true;
}

bool UActor::SetRotation(const Rotator& newRotation)
{
	// To do: return false if there isn't room

	Rotator delta = newRotation - Rotation();
	Rotation() = newRotation;
	TurnBasedActors(delta);
	return true;
}

// carried items and actors on movers should rotate with the actor their based on
void UActor::TurnBasedActors(const Rotator& deltaRotation)
{
	if ((deltaRotation.Yaw & 0xffff) == 0)
		return;
	Coords yawRot = Coords::YawRotation(deltaRotation.YawRadians());
	vec3 baseLoc = Location();
	for (size_t i = 0; i < BasedActors.size(); )
	{
		UActor* basedActor = BasedActors[i];
		if (!basedActor) { i++; continue; }
		vec3 basedLoc = basedActor->Location();
		vec3 rotatedOffset = yawRot * (basedLoc - baseLoc);
		basedActor->TryMove((baseLoc + rotatedOffset) - basedLoc, false, false);
		basedActor->SetRotation(basedActor->Rotation() + deltaRotation);
		if (UPawn* pawn = UObject::TryCast<UPawn>(basedActor))
			pawn->ViewRotation().Yaw += deltaRotation.Yaw;
		// UnrealScript events triggered in TryMove can call methods such as SetBase or Destroy, so need to guard while iterating.
		if (i < BasedActors.size() && BasedActors[i] == basedActor)
			i++;
	}
}

bool UActor::SetCollisionSize(float newRadius, float newHeight)
{
	// To do: return false if there isn't room

	XLevel()->Collision.RemoveFromCollision(this);
	CollisionRadius() = newRadius;
	CollisionHeight() = newHeight;
	XLevel()->Collision.AddToCollision(this);
	return true;
}

void UActor::PhysLanded(UActor* hitActor, const vec3& hitNormal)
{
	if (!hitActor)
		hitActor = Level();

	// Set the new base before calling the Landed event
	SetBase(hitActor, true);

	// landed on the floor
	CallEvent(this, EventName::Landed, { ExpressionValue::VectorValue(hitNormal) });

	if (Physics() == PHYS_Falling) // Landed event might have changed the physics mode
	{
		if (UObject::TryCast<UPawn>(this))
		{
			SetPhysics(PHYS_Walking);
		}
		else
		{
			SetPhysics(PHYS_None);
			Velocity() = vec3(0.0f);
		}
	}
}

bool UActor::HasLeftWorld()
{
	if (Region().ZoneNumber != 0)
		return false;

	CallEvent(this, EventName::FellOutOfWorld);
	return true;
}

void UActor::ApplyMovementAcceleration(float elapsed, float accelRate, float friction, float maxSpeed)
{
	if (dot(Acceleration(), Acceleration()) > 0.0001f)
	{
		// Acceleration must never exceed the acceleration rate
		float accelSpeed = length(Acceleration());
		vec3 accelDir = Acceleration() * (1.0f / accelSpeed);
		if (accelSpeed > accelRate)
			Acceleration() = accelDir * accelRate;

		float speed = length(Velocity());
		Velocity() = Velocity() - (Velocity() - accelDir * speed) * (friction * elapsed);
	}
	else
	{
		float speed = length(Velocity());
		if (speed > 0.0f)
		{
			float newSpeed = std::max(speed - speed * friction * 2.0f * elapsed, 0.0f);
			Velocity() = Velocity() * (newSpeed / speed);
		}
	}

	Velocity() = Velocity() + Acceleration() * elapsed;

	float speed = length(Velocity());
	if (speed > 0.0f && speed > maxSpeed)
		Velocity() = Velocity() * (maxSpeed / speed);
}

bool UActor::ShouldAbortMovementTick(uint8_t expectedPhysics)
{
	return bDeleteMe() || Physics() != expectedPhysics;
}

UPawn* UActor::PreparePawnMovementTick()
{
	UPawn* pawn = UObject::TryCast<UPawn>(this);
	if (!pawn)
		return nullptr;

	if (HasLeftWorld())
		return nullptr;

	OldLocation() = Location();
	bJustTeleported() = false;

	return pawn;
}

void UActor::FireHitWall(const CollisionHit& hit)
{
	CallEvent(this, EventName::HitWall, { ExpressionValue::VectorValue(hit.Normal), ExpressionValue::ObjectValue(hit.Actor ? hit.Actor : Level()) });
}

bool UActor::TryStepToGround(vec3 stepDownDelta)
{
	CollisionHit floorHit = TryMove(stepDownDelta, true);

	//check if floo was reached, or if we would be falling now
	if (floorHit.Fraction == 1.0f || floorHit.Normal.z < 0.7071f)
	{
		//if we would be falling, move back up
		return false;
	}

	// We could reach the ground. Step down there.
	floorHit = TryMove(stepDownDelta);
	if (floorHit.Fraction != 1.0f)
		SetBase(floorHit.Actor, true);
	return true;
}

void UActor::RecomputeVelocityFromDisplacement(float elapsed)
{
	if (!bJustTeleported())
		Velocity() = (Location() - OldLocation()) / elapsed;
}

std::pair<bool, vec3> UActor::CheckLocation(vec3 location, float radius, float height, bool check)
{
	// Search for a valid spot near the location

	if (!check)
		return { true, location };

	// Shrink the test box by a tiny amount so that resting exactly on a
	// floor or wall is not reported as an overlap.
	const float contactEpsilon = 0.1f;
	const float testRadius = std::max(radius - contactEpsilon, 0.0f);
	const float testHeight = std::max(height - contactEpsilon, 0.0f);

	auto fits = [&](const vec3& testLocation)
	{
		CollisionHitList hits = XLevel()->Collision.OverlapTest(testLocation, testHeight, testRadius, false, true, false);
		return hits.empty();
	};

	// Keep the exact requested location when it already fits. Jumping a whole
	// radius/height away from a valid spawn point made monsters appear shifted.
	if (fits(location))
		return { true, location };

	// Match UE1 ULevel::FindSpot: trace from the location toward the six
	// sides of the spawn box and slide out of each wall by the hit distance.
	// This moves the actor only as far as needed instead of jumping a full
	// radius/height, which used to put large monsters inside walls or make
	// their spawn fail completely.
	const vec3 extents(radius, radius, height);
	const float extentSize = length(extents);
	vec3 adjusted = location;

	auto adjust = [&](const vec3& offset, float traceLen)
	{
		if (traceLen <= 0.0f)
			return;
		auto hitList = XLevel()->Collision.Trace(adjusted, adjusted + offset, 0.0f, 0.0f, false, true, false);
		if (!hitList.empty() && hitList.front().Fraction < 1.0f)
		{
			adjusted += hitList.front().Normal * ((1.05f - hitList.front().Fraction) * traceLen);
		}
	};

	for (float dir = -1.0f; dir <= 1.0f; dir += 2.0f)
	{
		adjust(vec3(dir * extents.x, 0.0f, 0.0f), extents.x);
		adjust(vec3(0.0f, dir * extents.y, 0.0f), extents.y);
		adjust(vec3(0.0f, 0.0f, dir * extents.z), extents.z);
	}

	if (fits(adjusted))
		return { true, adjusted };

	const float diagonalTraceLen = extentSize + 2.0f;
	for (float dirX = -1.0f; dirX <= 1.0f; dirX += 2.0f)
	{
		for (float dirY = -1.0f; dirY <= 1.0f; dirY += 2.0f)
		{
			for (float dirZ = -1.0f; dirZ <= 1.0f; dirZ += 2.0f)
			{
				adjust(vec3(dirX * extents.x, dirY * extents.y, dirZ * extents.z), diagonalTraceLen);
			}
		}
	}

	if (fits(adjusted) && length(adjusted - location) <= 1.5f * extentSize)
		return { true, adjusted };

	return { false, location };
}

bool UActor::IsOverlapping(UActor* other)
{
	return XLevel()->Collision.IsOverlapping(this, other);
}

BoundingBox UActor::GetWorldCollisionBox(bool bVisual)
{
	LogUnimplemented("Actor.GetWorldCollisionBox");
	return {};
}

UObject* UActor::Trace(vec3& hitLocation, vec3& hitNormal, const vec3& traceEnd, const vec3& traceStart, bool bTraceActors, const vec3& extent)
{
	TraceFlags flags;
	flags.movers = true;
	flags.world = true;
	if (bTraceActors)
	{
		flags.pawns = true;
		flags.others = true;
		flags.onlyProjectiles = true;
	}

	// hack?
	if (IsA("ChallengeHUD"))
	{
		flags.zoneChanges = true;
	}

	CollisionHit hit = XLevel()->Collision.TraceFirstHit(traceStart, traceEnd, this, extent, flags);
	hitNormal = hit.Normal;
	hitLocation = traceStart + (traceEnd - traceStart) * hit.Fraction;
	return hit.Actor;
}

UObject* UActor::Trace(vec3& hitLocation, vec3& hitNormal, const vec3& traceEnd, const vec3& traceStart, bool bTraceActors, const vec3& extent, bool bTraceBSP, uint8_t BSPTraceFlags)
{
	LogUnimplemented("Actor.Trace() [U227 - BSPTraceFlags parameter isn't implemented");
	TraceFlags flags;
	flags.movers = true;
	flags.world = bTraceBSP;
	if (bTraceActors)
	{
		flags.pawns = true;
		flags.others = true;
		flags.onlyProjectiles = true;
	}

	// hack?
	if (IsA("ChallengeHUD"))
	{
		flags.zoneChanges = true;
	}

	CollisionHit hit = XLevel()->Collision.TraceFirstHit(traceStart, traceEnd, this, extent, flags);
	hitNormal = hit.Normal;
	hitLocation = traceStart + (traceEnd - traceStart) * hit.Fraction;
	return hit.Actor;
}

bool UActor::FastTrace(const vec3& traceEnd, const vec3& traceStart)
{
	return !XLevel()->Collision.TraceAnyHit(traceStart, traceEnd, this, false, true, false);
}

bool UActor::TraceSurfHitInfo(vec3& Start, vec3& End, vec3* HitLocation, vec3* HitNormal, UTexture* HitTex, int* HitFlags)
{
	const TraceFlags flags = {
		.movers = true,
		.world = true
	};

	const auto hit = XLevel()->Collision.TraceFirstHit(Start, End, this, vec3(), flags);

	if (!hit.Node)
		return false;

	if (HitLocation)
		*HitLocation = Start + (End - Start) * hit.Fraction;

	if (HitNormal)
		*HitNormal = hit.Normal;

	if (HitTex)
		HitTex = XLevel()->Model->Surfaces[hit.Node->Surf].Material;

	if (HitFlags)
		*HitFlags = hit.Node->NodeFlags;

	return true;
}

bool UActor::TraceThisActor(vec3& TraceEnd, vec3 TraceStart, vec3* HitLocation, vec3* HitNormal, std::optional<vec3> Extent)
{
	TraceFlags flags{
		.pawns = true,
		.movers = true,
		.others = true,
		.world = true
	};

	const auto hit = XLevel()->Collision.TraceFirstHit(TraceStart, TraceEnd, this, Extent ? *Extent : vec3(0.0f), flags);

	if (hit.Fraction == 1.0f)
		return false;

	if (HitLocation)
		*HitLocation = TraceStart + (TraceEnd - TraceStart) * hit.Fraction;

	if (HitNormal)
		*HitNormal = hit.Normal;

	return true;
}

CollisionHit UActor::TryMove(const vec3& delta, bool dryRun, bool isOwnBaseBlocking)
{
	// Static and non-movable objects can't move
	if (bStatic() || !bMovable())
	{
		CollisionHit hit;
		hit.Fraction = 0.0f;
		return hit;
	}

	// Avoid moving if movement is too small as the physics code doesn't like very small numbers
	if (dot(delta, delta) < 0.00000001f)
		return {};

	// Analyze what we will hit if we move as requested and stop if it is the level or a blocking actor
	bool useBlockPlayers = UObject::TryCast<UPlayerPawn>(this) || UObject::TryCast<UProjectile>(this);
	CollisionHit blockingHit;
	CollisionHitList hits;
	if (!Brush())
	{
		hits = XLevel()->Collision.Trace(Location(), Location() + delta, CollisionHeight(), CollisionRadius(), bCollideActors(), bCollideWorld(), false);
		if (bCollideWorld() || bBlockActors() || bBlockPlayers())
		{
			for (auto& hit : hits)
			{
				if (hit.Actor != Level())
				{
					bool isBlocking = ActorCanBlock(hit.Actor, this, useBlockPlayers);

					// We never hit ourselves or anything moving along with us
					if (isBlocking && (isOwnBaseBlocking || !hit.Actor->IsBasedOn(this)) && !IsBasedOn(hit.Actor))
					{
						blockingHit = hit;
						break;
					}
				}
				else
				{
					blockingHit = hit;
					break;
				}
			}
		}
	}

	// Log movement blocks with full details, throttled so the log does not spam.
	// Player blocks are always logged; NPC blocks need "collisionlog 1".
	// Dry runs (ground probes, AI reach tests) never log.
	bool isPlayer = IsPlayerActor(this);
	if (blockingHit.Actor && blockingHit.Fraction < 1.0f && !dryRun &&
		(GLogCollisionBlocks || (XCOM_DEBUG_COLLISION_LOG && isPlayer)) && dot(delta, delta) > 0.25f &&
		IsBlockingMoveDelta(delta, blockingHit.Normal))
	{
		// Throttle per (self, blocker, node), not just the very last key: a walking
		// tick can hit the actor and the wall behind it in turns, which made the
		// old single-entry throttle log both every frame.
		struct BlockLogKey { UActor* self; UActor* blocker; BspNode* node; std::chrono::steady_clock::time_point time; };
		static BlockLogKey recent[16] = {};
		static int recentNext = 0;
		auto now = std::chrono::steady_clock::now();
		bool shouldLog = true;
		for (auto& e : recent)
		{
			if (e.self == this && e.blocker == blockingHit.Actor && e.node == blockingHit.Node)
			{
				if (std::chrono::duration_cast<std::chrono::milliseconds>(now - e.time).count() < 750)
					shouldLog = false;
				else
					e.time = now;
				break;
			}
		}
		if (shouldLog)
		{
			recent[recentNext] = { this, blockingHit.Actor, blockingHit.Node, now };
			recentNext = (recentNext + 1) % 16;

			UActor* b = blockingHit.Actor;
			std::string selfCls = Class ? Class->Name.ToString() : std::string("null");
			vec3 from = Location();
			vec3 to = from + delta;
			std::ostringstream ss;
			ss << "MoveBlock: self=" << selfCls
			   << " from=(" << from.x << "," << from.y << "," << from.z << ")"
			   << " to=(" << to.x << "," << to.y << "," << to.z << ")"
			   << " delta=(" << delta.x << "," << delta.y << "," << delta.z << ")"
			   << " vel=(" << Velocity().x << "," << Velocity().y << "," << Velocity().z << ")"
			   << " frac=" << blockingHit.Fraction
			   << " normal=(" << blockingHit.Normal.x << "," << blockingHit.Normal.y << "," << blockingHit.Normal.z << ")";

			if (blockingHit.Node != nullptr)
			{
				// World geometry (BSP) or a brush actor (Mover) hit on a collision hull.
				// The node pointer belongs to the model that was traced (the level
				// model for static BSP, or the actor's own Brush model for a mover),
				// so never index the level model with a mover node pointer.
				UActor* brushOwner = (blockingHit.Actor && blockingHit.Actor->Brush()) ? blockingHit.Actor : nullptr;
				UModel* model = brushOwner ? brushOwner->Brush() : XLevel()->Model;
				int nodeIndex = -1;
				int headIndex = -1;
				if (model && !model->Nodes.empty() && blockingHit.Node >= model->Nodes.data() && blockingHit.Node < model->Nodes.data() + model->Nodes.size())
				{
					nodeIndex = (int)(blockingHit.Node - model->Nodes.data());
					if (blockingHit.NodeHead >= model->Nodes.data() && blockingHit.NodeHead < model->Nodes.data() + model->Nodes.size())
						headIndex = (int)(blockingHit.NodeHead - model->Nodes.data());
				}
				else
				{
					model = nullptr;
				}
				// Find the hull plane that produced the hit normal. This is the
				// actual blocker for BSP collisions; the leaf node plane logged
				// below is only the BSP splitter and can point elsewhere.
				int hullPlaneIndex = -1;
				const BspNode* hullPlaneNode = nullptr;
				bool hullPlaneFlipped = false;
				BBox hullBox = {};
				bool hasHullBox = false;
				if (model && blockingHit.Node->CollisionBound >= 0 &&
				    (size_t)blockingHit.Node->CollisionBound < model->LeafHulls.size())
				{
					const int32_t* hull = &model->LeafHulls[blockingHit.Node->CollisionBound];
					int hullCount = 0;
					while ((size_t)(blockingHit.Node->CollisionBound + hullCount) < model->LeafHulls.size() && hull[hullCount] >= 0)
						hullCount++;
					for (int i = 0; i < hullCount; i++)
					{
						bool flipped = !!(hull[i] & 0x40000000);
						int idx = hull[i] & 0x3fffffff;
						if ((size_t)idx >= model->Nodes.size())
							continue;
						const BspNode* hn = &model->Nodes[idx];
						dvec3 n((double)hn->PlaneX, (double)hn->PlaneY, (double)hn->PlaneZ);
						if (flipped)
							n = -n;
						dvec3 diff = n - dvec3(blockingHit.Normal);
						if (dot(diff, diff) < 0.05)
						{
							hullPlaneIndex = idx;
							hullPlaneNode = hn;
							hullPlaneFlipped = flipped;
							break;
						}
					}
					if (hullCount > 0 && (size_t)(blockingHit.Node->CollisionBound + hullCount + 7) <= model->LeafHulls.size())
					{
						const vec3* bboxStart = (const vec3*)(&hull[hullCount + 1]);
						hullBox.min = bboxStart[0];
						hullBox.max = bboxStart[1];
						hasHullBox = true;
					}
				}

				if (brushOwner)
				{
					ss << " hit=BrushActor class=" << (brushOwner->Class ? brushOwner->Class->Name.ToString() : std::string("null"))
					   << " name=" << brushOwner->Name.ToString()
					   << " bStatic=" << (brushOwner->bStatic() ? 1 : 0)
					   << " bNoDelete=" << (brushOwner->bNoDelete() ? 1 : 0)
					   << " bHidden=" << (brushOwner->bHidden() ? 1 : 0)
					   << " DrawType=" << (int)brushOwner->DrawType()
					   << " bBlockActors=" << (brushOwner->bBlockActors() ? 1 : 0)
					   << " bBlockPlayers=" << (brushOwner->bBlockPlayers() ? 1 : 0)
					   << " bCollideActors=" << (brushOwner->bCollideActors() ? 1 : 0)
					   << " bCollideWorld=" << (brushOwner->bCollideWorld() ? 1 : 0)
					   << " Physics=" << (int)brushOwner->Physics()
					   << " R=" << brushOwner->CollisionRadius()
					   << " H=" << brushOwner->CollisionHeight()
					   << " loc=(" << brushOwner->Location().x << "," << brushOwner->Location().y << "," << brushOwner->Location().z << ")"
					   << " rot=(" << brushOwner->Rotation().Pitch << "," << brushOwner->Rotation().Yaw << "," << brushOwner->Rotation().Roll << ")"
					   << " prePivot=(" << brushOwner->PrePivot().x << "," << brushOwner->PrePivot().y << "," << brushOwner->PrePivot().z << ")";
				}
				else
				{
					ss << " hit=BSP";
				}
				if (nodeIndex >= 0) ss << " nodeIndex=" << nodeIndex;
				if (headIndex >= 0) ss << " nodeHead=" << headIndex;
				if (hullPlaneIndex >= 0)
				{
					ss << " hullPlane=" << hullPlaneIndex
					   << " hullFlip=" << (hullPlaneFlipped ? 1 : 0)
					   << " hullNormal=(" << (hullPlaneNode ? hullPlaneNode->PlaneX : 0.0f) << ","
					                      << (hullPlaneNode ? hullPlaneNode->PlaneY : 0.0f) << ","
					                      << (hullPlaneNode ? hullPlaneNode->PlaneZ : 0.0f) << ")"
					   << " hullW=" << (hullPlaneNode ? hullPlaneNode->PlaneW : 0.0f);
				}
				if (hasHullBox)
					ss << " hullBox=(" << hullBox.min.x << "," << hullBox.min.y << "," << hullBox.min.z << ")/"
					   << "(" << hullBox.max.x << "," << hullBox.max.y << "," << hullBox.max.z << ")";
				ss << " nodeFlags=" << (int)blockingHit.Node->NodeFlags
				   << " surf=" << blockingHit.Node->Surf
				   << " plane=(" << blockingHit.Node->PlaneX << "," << blockingHit.Node->PlaneY << "," << blockingHit.Node->PlaneZ << "," << blockingHit.Node->PlaneW << ")";
				if (model && blockingHit.Node->Surf >= 0 && (size_t)blockingHit.Node->Surf < model->Surfaces.size())
				{
					const BspSurface& surf = model->Surfaces[blockingHit.Node->Surf];
					ss << " polyFlags=" << surf.PolyFlags
					   << " material=" << (surf.Material ? surf.Material->Name.ToString() : std::string("null"));
				}
			}
			else
			{
				// Actor hit.
				std::string blockerCls = b->Class ? b->Class->Name.ToString() : std::string("null");
				ss << " hit=Actor class=" << blockerCls << " name=" << b->Name.ToString()
				   << " bStatic=" << (b->bStatic() ? 1 : 0)
				   << " bNoDelete=" << (b->bNoDelete() ? 1 : 0)
				   << " bHidden=" << (b->bHidden() ? 1 : 0)
				   << " DrawType=" << (int)b->DrawType()
				   << " bBlockActors=" << (b->bBlockActors() ? 1 : 0)
				   << " bBlockPlayers=" << (b->bBlockPlayers() ? 1 : 0)
				   << " bCollideActors=" << (b->bCollideActors() ? 1 : 0)
				   << " bCollideWorld=" << (b->bCollideWorld() ? 1 : 0)
				   << " Physics=" << (int)b->Physics()
				   << " bProjTarget=" << (b->bProjTarget() ? 1 : 0)
				   << " R=" << b->CollisionRadius()
				   << " H=" << b->CollisionHeight()
				   << " loc=(" << b->Location().x << "," << b->Location().y << "," << b->Location().z << ")"
				   << " extents=(" << b->Collision.Extents.x << "," << b->Collision.Extents.y << "," << b->Collision.Extents.z << ")"
				   << " bbox=(" << (b->Collision.Location.x - b->Collision.Extents.x) << "," << (b->Collision.Location.y - b->Collision.Extents.y) << "," << (b->Collision.Location.z - b->Collision.Extents.z) << ")"
				   << "/" << (b->Collision.Location.x + b->Collision.Extents.x) << "," << (b->Collision.Location.y + b->Collision.Extents.y) << "," << (b->Collision.Location.z + b->Collision.Extents.z) << ")"
				   << " hasBrush=" << (b->Brush() ? 1 : 0);
			if (b->Brush())
			{
				BBox bb = b->Brush()->BoundingBox;
				ss << " brushBBox=(" << bb.min.x << "," << bb.min.y << "," << bb.min.z << ")/"
				   << "(" << bb.max.x << "," << bb.max.y << "," << bb.max.z << ")";
			}
			}
			std::string msg = ss.str();
			GLastMoveBlockInfo = msg;
			LogMessage(msg);
		}
	}

	if (dryRun)
		return blockingHit;

	vec3 actuallyMoved = delta * blockingHit.Fraction;
	vec3 OldLocation = Location();

	XLevel()->Collision.RemoveFromCollision(this);
	Location() += actuallyMoved;
	XLevel()->Collision.AddToCollision(this);

	for (size_t i = 0; i < BasedActors.size(); )
	{
		UActor* basedActor = BasedActors[i];
		basedActor->TryMove(actuallyMoved, false, false);
		// UnrealScript events triggered in TryMove can call methods such as SetBase or Destroy, so need to guard while iterating.
		if (i < BasedActors.size() && BasedActors[i] == basedActor)
			i++;
	}

	// Notify actor of encroachment
	if (Brush() && (bBlockPlayers() || bBlockActors() || bCollideActors()))
	{
		Array<UActor*> encroachingActors = XLevel()->Collision.EncroachingActors(this);
		for (UActor* actor : encroachingActors)
		{
			if (actor == this || actor->Brush())
				continue;

			bool isBlocking = ActorCanBlock(actor, this, useBlockPlayers);

			if (isBlocking)
			{
				bool stopMovement = CallEvent(this, EventName::EncroachingOn, { ExpressionValue::ObjectValue(actor) }).ToBool();
				if (stopMovement)
				{
					if (GLogCollisionBlocks || (XCOM_DEBUG_COLLISION_LOG && isPlayer))
					{
						std::ostringstream ss;
						ss << "EncroachingStop: self=" << (Class ? Class->Name.ToString() : std::string("null"))
						   << " from=(" << OldLocation.x << "," << OldLocation.y << "," << OldLocation.z << ")"
						   << " wanted=(" << Location().x << "," << Location().y << "," << Location().z << ")"
						   << " actor=" << (actor->Class ? actor->Class->Name.ToString() : std::string("null"))
						   << " name=" << actor->Name.ToString()
						   << " bStatic=" << (actor->bStatic() ? 1 : 0)
						   << " bHidden=" << (actor->bHidden() ? 1 : 0)
						   << " bBlockActors=" << (actor->bBlockActors() ? 1 : 0)
						   << " bBlockPlayers=" << (actor->bBlockPlayers() ? 1 : 0)
						   << " R=" << actor->CollisionRadius()
						   << " H=" << actor->CollisionHeight()
						   << " loc=(" << actor->Location().x << "," << actor->Location().y << "," << actor->Location().z << ")";
						std::string msg = ss.str();
						GLastMoveBlockInfo = msg;
						LogMessage(msg);
					}
					XLevel()->Collision.RemoveFromCollision(this);
					Location() = OldLocation;
					XLevel()->Collision.AddToCollision(this);

					CollisionHit hit;
					hit.Fraction = 0.0f;
					return hit;
				}
			}
		}

		for (UActor* actor : encroachingActors)
		{
			if (actor == this)
				continue;

			bool isBlocking = ActorCanBlock(actor, this, useBlockPlayers);

			if (isBlocking)
				CallEvent(actor, EventName::EncroachedBy, { ExpressionValue::ObjectValue(this) }).ToBool();
		}
	}

	// Send bump notification if we hit an actor
	if (blockingHit.Actor && blockingHit.Actor != Level())
	{
		if (!blockingHit.Actor->IsBasedOn(this))
		{
			CallEvent(blockingHit.Actor, EventName::Bump, { ExpressionValue::ObjectValue(this) });
			CallEvent(this, EventName::Bump, { ExpressionValue::ObjectValue(blockingHit.Actor) });
		}
	}

	// Send touch notifications for anything we crossed while moving
	for (auto& hit : hits)
	{
		if (hit.Fraction >= blockingHit.Fraction)
			break;

		if (hit.Actor != Level() && !hit.Actor->IsBasedOn(this) && !IsBasedOn(hit.Actor) && bCollideActors() && hit.Actor->bCollideActors())
		{
			// We can't touch stuff we are blocked by
			bool isBlocking = ActorCanBlock(hit.Actor, this, useBlockPlayers);
			if (!isBlocking)
				Touch(hit.Actor);
		}
	}

	// Untouch everything we aren't overlapping anymore
	if (engine->LaunchInfo.IsUnrealTournament_469())
	{
		for (const auto actor : Touching_UT469())
			if (actor && !IsOverlapping(actor))
				UnTouch(actor);
	}
	else
	{
		for (const auto actor : Touching())
			if (actor && !IsOverlapping(actor))
				UnTouch(actor);
	}

	UpdateActorZone();

	return blockingHit;
}

CollisionHit UActor::TryMoveSmooth(const vec3& delta)
{
	CollisionHit hit = TryMove(delta);
	if (hit.Fraction != 1.0f)
	{
		// We hit a slope. Try to follow it.
		vec3 alignedDelta = (delta - hit.Normal * dot(delta, hit.Normal)) * (1.0f - hit.Fraction);
		if (dot(delta, alignedDelta) >= 0.0f) // Don't end up going backwards
		{
			CollisionHit hit2 = TryMove(alignedDelta);
			return hit2; // XXX: does this break anything?
		}
	}

	return hit;
}
