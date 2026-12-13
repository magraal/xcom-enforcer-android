#pragma once

#include "Packages/Core/UObject.h"
#include "Math/vec.h"
#include "Math/rotator.h"

class NEnforcerPlayer
{
public:
	static void RegisterFunctions();

	static void CalcEnforcerView(UObject* Self, vec3& CameraLocation, Rotator& CameraRotation, float dist);
	static void GetItemUpgradeCost(UObject* Self, int ItemID, int& ReturnValue);
	static void GetZone(UObject* Self, const vec3& InVector, UObject*& ReturnValue);
	static void SetActorFreeze(UObject* Self, UObject* InActor, bool Freeze);
	static void SetupEnhancements(UObject* Self);
};
