#include "Precomp.h"
#include "NEnforcerPlayer.h"
#include "VM/NativeFunc.h"
#include "Packages/Engine/Actors/UActor.h"
#include "Utils/Logger.h"

void NEnforcerPlayer::RegisterFunctions()
{
	RegisterVMNativeFunc_3("EnforcerPlayer", "CalcEnforcerView", &NEnforcerPlayer::CalcEnforcerView, 0);
	RegisterVMNativeFunc_2("EnforcerPlayer", "GetItemUpgradeCost", &NEnforcerPlayer::GetItemUpgradeCost, 0);
	RegisterVMNativeFunc_2("EnforcerPlayer", "GetZone", &NEnforcerPlayer::GetZone, 0);
	RegisterVMNativeFunc_2("EnforcerPlayer", "SetActorFreeze", &NEnforcerPlayer::SetActorFreeze, 0);
	RegisterVMNativeFunc_0("EnforcerPlayer", "SetupEnhancements", &NEnforcerPlayer::SetupEnhancements, 0);
}

void NEnforcerPlayer::CalcEnforcerView(UObject* Self, vec3& CameraLocation, Rotator& CameraRotation, float dist)
{
	// X-COM: Enforcer uses a camera behind the player. The script passes the
	// wanted distance and gets the camera position and rotation back.
	UActor* self = UObject::Cast<UActor>(Self);
	if (!self)
		return;

	Rotator rotation = self->Rotation();
	vec3 forward = Coords::Rotation(rotation).XAxis;

	vec3 eye = self->Location();
	if (Self->HasProperty("BaseEyeHeight"))
		eye.z += Self->GetFloat("BaseEyeHeight");

	if (dist <= 0.0f)
		dist = 192.0f;

	vec3 cameraLocation = eye - forward * dist + vec3(0.0f, 0.0f, 24.0f);

	// Keep the camera out of the world when the player stands near a wall.
	vec3 hitLocation, hitNormal;
	UObject* hit = self->Trace(hitLocation, hitNormal, cameraLocation, eye, false, vec3(0.0f));
	if (hit)
		cameraLocation = hitLocation + hitNormal * 8.0f;

	vec3 lookAt = eye + forward * 1024.0f;

	CameraLocation = cameraLocation;
	CameraRotation = Rotator::FromVector(lookAt - cameraLocation);
}

void NEnforcerPlayer::GetItemUpgradeCost(UObject* Self, int ItemID, int& ReturnValue)
{
	// The original engine looks the cost up in its native item table. The
	// script also carries the prices, so the cheapest safe answer is zero.
	ReturnValue = 0;
}

void NEnforcerPlayer::GetZone(UObject* Self, const vec3& InVector, UObject*& ReturnValue)
{
	// Nothing in the mission setup needs a zone yet. Return none.
	ReturnValue = nullptr;
}

void NEnforcerPlayer::SetActorFreeze(UObject* Self, UObject* InActor, bool Freeze)
{
	// Stop or resume an actor. The script freezes actors for cutscenes and
	// death animations; that is still missing here, so do nothing for now.
}

void NEnforcerPlayer::SetupEnhancements(UObject* Self)
{
	// The original engine rebuilds the weapon and armor enhancements from the
	// owned items here. Nothing is enhanced until the inventory code exists.
}
