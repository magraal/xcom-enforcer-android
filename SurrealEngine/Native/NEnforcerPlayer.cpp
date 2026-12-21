#include "Precomp.h"
#include "NEnforcerPlayer.h"
#include "VM/NativeFunc.h"
#include "Packages/Engine/Actors/UActor.h"
#include "Packages/Engine/Actors/Info/ULevelInfo.h"
#include "Packages/Engine/Resources/Level/ULevel.h"
#include "Packages/Engine/Resources/Level/UModel.h"
#include "Packages/Core/UClass.h"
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
	// The original engine looks the cost up in its native item table.
	// Returning 0 made every research upgrade free (DataPoints >= 0 is
	// always true and the script deducts 0). Use a positive, escalating
	// cost table so DataPoints must be earned before an upgrade is bought.
	// Tier 0 is the cheapest; later items cost more.
	static const int UpgradeCosts[] =
	{
		100, 150, 200, 250, 300, 350, 400, 450,
		500, 600, 700, 800, 900, 1000, 1200, 1500
	};
	const int tableSize = (int)(sizeof(UpgradeCosts) / sizeof(UpgradeCosts[0]));
	int index = ItemID < 0 ? -ItemID : ItemID;
	ReturnValue = UpgradeCosts[index % tableSize];
}

void NEnforcerPlayer::GetZone(UObject* Self, const vec3& InVector, UObject*& ReturnValue)
{
	// Return the zone that contains InVector. Some Enforcer script paths use
	// this for cutscene/camera setup; returning None caused Accessed None
	// script errors and aborted the whole function.
	ReturnValue = nullptr;
	UActor* actor = UObject::TryCast<UActor>(Self);
	if (!actor || !actor->XLevel() || !actor->XLevel()->Model)
		return;
	PointRegion region = actor->XLevel()->Model->FindRegion(InVector, actor->Level());
	if (region.Zone)
		ReturnValue = static_cast<UObject*>(region.Zone);
	else
		ReturnValue = static_cast<UObject*>(actor->Level());
}

void NEnforcerPlayer::SetActorFreeze(UObject* Self, UObject* InActor, bool Freeze)
{
	// Stop or resume an actor. The script freezes actors for cutscenes and
	// death animations. Freeze by putting the actor into stasis and stopping
	// its movement/physics so it cannot wander during the cutscene.
	auto actor = UObject::TryCast<UActor>(InActor);
	if (!actor)
		return;

	LogMessage(std::string("Cutscene: SetActorFreeze actor=") + actor->Name.ToString() +
		" class=" + (actor->Class ? actor->Class->Name.ToString() : std::string("None")) +
		" freeze=" + (Freeze ? "1" : "0"));

	if (Freeze)
	{
		actor->bStasis() = true;
		actor->bForceStasis() = true;
		actor->Velocity() = vec3(0.0f);
		actor->Acceleration() = vec3(0.0f);
	}
	else
	{
		actor->bStasis() = false;
		actor->bForceStasis() = false;
	}
}

void NEnforcerPlayer::SetupEnhancements(UObject* Self)
{
	// Log once so a skipped Enforcer setup native is visible in Logcat.
	static bool logged = false;
	if (!logged)
	{
		logged = true;
		LogMessage("Cutscene/Player: SetupEnhancements called (native setup skipped)");
	}
}
