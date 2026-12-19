
#include "Precomp.h"
#include "UActor.h"
#include "VM/ScriptCall.h"
#include "Packages/Engine/Actors/Decoration/UDecoration.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Actors/Brush/UMover.h"
#include "Packages/Engine/Actors/Pawn/UPlayerPawn.h"
#include "Packages/Engine/Resources/Level/ULevel.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include "Engine.h"
#include <chrono>
#include <sstream>

extern std::string GLastMoveBlockInfo;

#if defined(NDEBUG)
#define XCOM_DEBUG_COLLISION_LOG 0
#else
#define XCOM_DEBUG_COLLISION_LOG 1
#endif

bool UActor::ShouldAbortJumping(UPawn* pawn, vec3 oldPosition, vec3 stepDownDelta)
{
	//check if we can still walk, if so, nothing changes
	if (TryStepToGround(stepDownDelta))
	{
		return false;
	}

			if (pawn->bCanJump())
		{
			CallEvent(this, EventName::MayFall);

			//the pawn decides to not jump over the ledge,
			//stop imediately and backtrack
			if (!pawn->bCanJump())
			{
				if (XCOM_DEBUG_COLLISION_LOG && UObject::TryCast<UPlayerPawn>(this))
			{
				static std::chrono::steady_clock::time_point lastAbortLog;
				auto now = std::chrono::steady_clock::now();
				if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastAbortLog).count() > 1000)
				{
					lastAbortLog = now;
					std::ostringstream ss;
					ss << "MoveAbortLedge: self=PlayerPawn at=(" << Location().x << "," << Location().y << "," << Location().z << ")"
					   << " old=(" << oldPosition.x << "," << oldPosition.y << "," << oldPosition.z << ")"
					   << " stepDown=(" << stepDownDelta.x << "," << stepDownDelta.y << "," << stepDownDelta.z << ")"
					   << " reason=CanJump false";
					LogMessage(ss.str());
				}
			}
			Velocity() = vec3(0.0f);
			Acceleration() = vec3(0.0f);
			TryMove(oldPosition - Location());
			return true;
		}
	}

	SetPhysics(PHYS_Falling);
	SetBase(nullptr, true);
	return false;
}

void UActor::TickLadder(float elapsed)
{
	UPawn* pawn = PreparePawnMovementTick();
	if (!pawn)
		return;

	// Update the actor velocity based on the acceleration and zone

	UZoneInfo* zone = Region().Zone;
	UPlayerPawn* player = UObject::TryCast<UPlayerPawn>(this);

	bool isCrouching = player && player->bIsWalking();
	float accelRate = pawn->AccelRate() * (isCrouching ? 0.3f : 1.0f);
	float maxSpeed = (player ? player->GroundSpeed() : pawn->GroundSpeed() * pawn->DesiredSpeed()) * (isCrouching ? 0.3f : 1.0f);
	ApplyMovementAcceleration(elapsed, accelRate, zone->ZoneGroundFriction(), maxSpeed);

	float timeLeft = elapsed;
	vec3 vel = Velocity() + zone->ZoneVelocity() * elapsed * 25.0f;

	vel.z += dot(vel, LadderDirection);

	if (length(vel))
	{
		for (int iteration = 0; timeLeft > 0.0f && iteration < 5; iteration++)
		{
			if (ShouldAbortMovementTick(PHYS_Walking))
				break;

			vec3 moveDelta = vel * timeLeft;

			CollisionHit hit = TryMove(moveDelta);
			timeLeft -= timeLeft * hit.Fraction;
			moveDelta = vel * timeLeft;

			if (hit.Fraction < 1.0f)
			{
				// We hit a wall
				FireHitWall(hit);

				vec3 alignedDelta = (moveDelta - hit.Normal * dot(moveDelta, hit.Normal)) * (1.0f - hit.Fraction);
				if (dot(moveDelta, alignedDelta) >= 0.0f) // Don't end up going backwards
				{
					hit = TryMove(alignedDelta);
					timeLeft -= timeLeft * hit.Fraction;
					if (hit.Fraction < 1.0f)
					{
						FireHitWall(hit);
					}
				}
				else
				{
					timeLeft = 0.0f;
				}
			}
		}
	}

	RecomputeVelocityFromDisplacement(elapsed);

	// Is the ladder still there?
	bool foundLadder = false;
	TraceFlags flags;
	flags.world = true;
	CollisionHitList hits = XLevel()->Collision.Trace(Location(), Location() + LadderDirection * (CollisionRadius() * 2.0f), CollisionHeight(), CollisionRadius(), bCollideActors(), bCollideWorld(), false);
	for (auto& hit : hits)
	{
		if (hit.Actor == Level() && hit.Node && hit.Node->Surf >= 0)
		{
			const BspSurface& surface = XLevel()->Model->Surfaces[hit.Node->Surf];
			if (surface.Material && surface.Material->Outer() && surface.Material->Outer()->Name == "Ladder")
			{
				foundLadder = true;
				break;
			}
		}
	}
	if (!foundLadder)
		LadderMode = false;
}

void UActor::TickWalking(float elapsed)
{
	if (LadderMode)
	{
		TickLadder(elapsed);
		return;
	}

	// Only pawns can walk!
	UPawn* pawn = PreparePawnMovementTick();
	if (!pawn)
		return;

	// Update the actor velocity based on the acceleration and zone

	UZoneInfo* zone = Region().Zone;
	UPlayerPawn* player = UObject::TryCast<UPlayerPawn>(this);
	bool isCrouching = player && player->bIsWalking();

	Velocity().z = 0.0f;

	float accelRate = pawn->AccelRate() * (isCrouching ? 0.3f : 1.0f);
	float maxSpeed = (player ? player->GroundSpeed() : pawn->GroundSpeed() * pawn->DesiredSpeed()) * (isCrouching ? 0.3f : 1.0f);
	ApplyMovementAcceleration(elapsed, accelRate, zone->ZoneGroundFriction(), maxSpeed);

	Velocity().z = 0.0f;

	// The classic step up, move and step down algorithm:

	float gravityDirection = zone->ZoneGravity().z > 0.0f ? 1.0f : -1.0f;
	float stepHeight = std::max(pawn->MaxStepHeight(), 25.0f);
	vec3 stepUpDelta(0.0f, 0.0f, -gravityDirection * stepHeight);
	vec3 stepDownDelta(0.0f, 0.0f, gravityDirection * stepHeight * stepDownDeltaFactor);

	// "Step up and move" as long as we have time left and only hitting surfaces with low enough slope that it could be walked
	float timeLeft = elapsed;
	vec3 vel = Velocity() + zone->ZoneVelocity() * elapsed * 25.0f;

	//old position for tracking
	vec3 oldPosition = Location();
	vec3 tickStartLocation = oldPosition;
	vec3 wantedMove = vel * elapsed;

	// Throttled movement sample for the player so logcat shows where the player
	// is trying to go even when nothing blocks it.
	if (player && XCOM_DEBUG_COLLISION_LOG && length(vel) > 1.0f)
	{
		static std::chrono::steady_clock::time_point lastMoveLog;
		auto now = std::chrono::steady_clock::now();
		if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastMoveLog).count() > 1000)
		{
			lastMoveLog = now;
			std::ostringstream ss;
			ss << "PlayerMove: at=(" << Location().x << "," << Location().y << "," << Location().z << ")"
			   << " vel=(" << vel.x << "," << vel.y << "," << vel.z << ")"
			   << " delta=(" << wantedMove.x << "," << wantedMove.y << "," << wantedMove.z << ")"
			   << " target=(" << (Location().x + wantedMove.x) << "," << (Location().y + wantedMove.y) << "," << (Location().z + wantedMove.z) << ")"
			   << " R=" << CollisionRadius() << " H=" << CollisionHeight()
			   << " bCollideActors=" << (bCollideActors() ? 1 : 0)
			   << " bCollideWorld=" << (bCollideWorld() ? 1 : 0)
			   << " bBlockPlayers=" << (bBlockPlayers() ? 1 : 0)
			   << " bBlockActors=" << (bBlockActors() ? 1 : 0)
			   << " MaxStepHeight=" << pawn->MaxStepHeight()
			   << " Physics=" << (int)Physics();
			LogMessage(ss.str());
		}
	}

	//included Z in check - if its not 0 due to Zone properties, no action would have been taken previously
	//could lead to latend bugs
	if (length(vel) > 0)
	{
		for (int iteration = 0; timeLeft > 0.0f && iteration < 5; iteration++)
		{
			if (ShouldAbortMovementTick(PHYS_Walking))
				break;

			vec3 moveDelta = vel * timeLeft;

			//movement logic was inverted, causing overhaed buttons to be to easy to push
			// -> kevlar suit button in VortexRikers activates by moving under it
			//alternative approach: first move without stepUp -> only step up on collision
			//also yields a simpler code path since it avoids the need for "headbump" checks

			// try move forward
			CollisionHit hit = TryMove(moveDelta);
			timeLeft -= timeLeft * hit.Fraction;
			moveDelta = vel * timeLeft;

			if (engine->LaunchInfo.IsDeusEx() && hit.Actor == Level() && hit.Node && hit.Node->Surf >= 0)
			{
				const BspSurface& surface = engine->Level->Model->Surfaces[hit.Node->Surf];
				if (surface.Material && surface.Material->Outer() && surface.Material->Outer()->Name == "Ladder")
				{
					LadderMode = true;
					LadderDirection = -hit.Normal;
					return;
				}
			}

			//check for fall and backtrack
			if (ShouldAbortJumping(pawn, oldPosition, stepDownDelta))
				return;

			// if hit, step up and try again - maybe there was a ledge to get over
			if (hit.Fraction < 1.0f)
			{
				TryMove(stepUpDelta);
				oldPosition = Location();
				hit = TryMove(moveDelta);
				timeLeft -= timeLeft * hit.Fraction;

				//check for fall and backtrack
				if (ShouldAbortJumping(pawn, oldPosition, stepDownDelta * 2.0f))
				{
					TryMove(-stepUpDelta);
					return;
				}

				// move back down to original vertical position
				TryMove(-stepUpDelta);
			}

			oldPosition = Location();

			if (hit.Fraction < 1.0f)
			{
				bool handled = false;
				if (player && hit.Actor != Level() && hit.Actor != nullptr &&
					UObject::IsType<UDecoration>(hit.Actor) && UObject::Cast<UDecoration>(hit.Actor)->bPushable() && dot(hit.Normal, moveDelta) < -0.9f)
				{
					// We hit a pushable decoration that is facing our movement direction
					//why does hitting a pushable decoration set the teleport flag?
					bJustTeleported() = true;
					if (Mass() > 0.0f)
						vel = Velocity() = Velocity() * Mass() / (Mass() + hit.Actor->Mass());
					else
						vel = vec3(0.0f);
					FireHitWall(hit);
					timeLeft = 0.0f;
					handled = true;
				}

				// Slide along the blocking surface. This must work for actors as
				// well as BSP walls, or the player sticks to every invisible
				// blocker, crate and mover edge instead of walking around it.
				// Treat any wall that is not a floor or ceiling as a wall, so a
				// monster that meets a wall slides along it instead of sticking.
				bool worldWall = hit.Actor == Level() && hit.Normal.z < 0.5f && hit.Normal.z > -0.5f;
				bool actorBlock = hit.Actor != Level() && hit.Actor != nullptr && hit.Actor->bCollideActors();
				if (!handled && (worldWall || actorBlock))
				{
					if (worldWall)
						FireHitWall(hit);

					vec3 alignedDelta = (moveDelta - hit.Normal * dot(moveDelta, hit.Normal)) * (1.0f - hit.Fraction);
					if (dot(moveDelta, alignedDelta) >= 0.0f) // Don't end up going backwards
					{
						hit = TryMove(alignedDelta);
						timeLeft -= timeLeft * hit.Fraction;
						if (hit.Fraction < 1.0f && hit.Actor == Level())
						{
							FireHitWall(hit);
						}
					}
					else
					{
						timeLeft = 0.0f;
					}
				}
			}

			//check for fall and backtrack
			if (ShouldAbortJumping(pawn, oldPosition, stepDownDelta))
				return;
		}
	}
	else
	{
		// Can we reach the ground from here?
		if (!TryStepToGround(stepDownDelta))
		{
			SetPhysics(PHYS_Falling);
			SetBase(nullptr, true);
		}
	}

	// Report a stopped or heavily snagged player move, with the last blocker so
	// the exact cause stays next to the movement values.
	if (player && XCOM_DEBUG_COLLISION_LOG)
	{
		vec3 actualMove = Location() - tickStartLocation;
		float wantLen = length(wantedMove);
		float actualLen = length(actualMove);
		if (wantLen > 0.5f && actualLen < wantLen * 0.35f)
		{
			static std::chrono::steady_clock::time_point lastSnagLog;
			auto now = std::chrono::steady_clock::now();
			if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastSnagLog).count() > 500)
			{
				lastSnagLog = now;
				std::ostringstream ss;
				ss << "MoveStopped: self=PlayerPawn from=(" << tickStartLocation.x << "," << tickStartLocation.y << "," << tickStartLocation.z << ")"
				   << " to=(" << Location().x << "," << Location().y << "," << Location().z << ")"
				   << " wanted=(" << wantedMove.x << "," << wantedMove.y << "," << wantedMove.z << ")"
				   << " actual=(" << actualMove.x << "," << actualMove.y << "," << actualMove.z << ")"
				   << " wantedLen=" << wantLen
				   << " actualLen=" << actualLen;
				if (!GLastMoveBlockInfo.empty())
					ss << " lastBlock={" << GLastMoveBlockInfo << "}";
				LogMessage(ss.str());
			}
		}
	}

	RecomputeVelocityFromDisplacement(elapsed);
	Velocity().z = 0.0f;
}
