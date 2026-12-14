
#include "Precomp.h"
#include "NativeFunc.h"
#include "Packages/Core/UFunction.h"
#include "Utils/Logger.h"

Array<UFunction*> NativeFunctions::FuncByIndex;
Array<NativeFuncHandler> NativeFunctions::NativeByIndex;
std::map<std::pair<NameString, NameString>, NativeFuncHandler> NativeFunctions::NativeByName;
Array<LatentRunState> NativeFunctions::LatentActionByIndex;
std::map<LatentRunState, int> NativeFunctions::IndexForLatentAction;
static std::map<int, std::string> NativeHandlerNameByIndex;
static std::map<std::string, int> NativeIndexByName;
static std::map<int, std::string> NativeFuncNameByIndex;
static std::map<std::string, int> NativeIndexByFuncName;

static std::string NativeKey(const NameString& className, const NameString& funcName)
{
	return className.ToString() + "." + funcName.ToString();
}

void NativeFunctions::RegisterHandler(const NameString& className, const NameString& funcName, int nativeIndex, NativeFuncHandler handler)
{
	if (nativeIndex != 0)
	{
		if (nativeIndex == 2054 && funcName == "GetSoundLength") // DeusEx got two native functions with same intrinsic value!
			return;

		const std::string key = NativeKey(className, funcName);
		NativeIndexByName[key] = nativeIndex;
		if (NativeByIndex.size() <= (size_t)nativeIndex) NativeByIndex.resize((size_t)nativeIndex + 1);

		if (NativeByIndex[nativeIndex] != nullptr)
		{
			const std::string oldName = NativeHandlerNameByIndex[nativeIndex];
			LogMessage("Native index conflict: " + std::to_string(nativeIndex) + " keeps " + oldName + ", skips " + key);
			return;
		}

		NativeByIndex[nativeIndex] = handler;
		NativeHandlerNameByIndex[nativeIndex] = key;
	}
	else
	{
		NativeByName[{ funcName, className }] = handler;
	}
}

void NativeFunctions::RegisterNativeFunc(UFunction* func)
{
	int nativeIndex = func->NativeFuncIndex;
	
	if (nativeIndex != 0)
	{
		if (nativeIndex == 2054 && func->Name == "GetSoundLength") // DeusEx got two native functions with same intrinsic value!
			return;

		const std::string key = UObject::GetUClassFullName(func).ToString();

		// UT99/Enforcer packages can reuse a built-in slot for a different native.
		// Keep the first owner, but remap this function to the engine's native
		// index for the same class.function name when we have one.
		if (FuncByIndex.size() <= (size_t)nativeIndex) FuncByIndex.resize((size_t)nativeIndex + 1);
		if (FuncByIndex[nativeIndex] != nullptr)
		{
			const std::string oldName = NativeFuncNameByIndex[nativeIndex];
			if (oldName == key)
				return;

			auto it = NativeIndexByName.find(key);
			if (it != NativeIndexByName.end())
			{
				const int remapped = it->second;
				if (FuncByIndex.size() <= (size_t)remapped) FuncByIndex.resize((size_t)remapped + 1);
				if (!FuncByIndex[remapped] || NativeFuncNameByIndex[remapped] == key)
				{
					FuncByIndex[remapped] = func;
					NativeFuncNameByIndex[remapped] = key;
					func->NativeFuncIndex = remapped;
					LogMessage("Native index remap: " + key + " from " + std::to_string(nativeIndex) + " to " + std::to_string(remapped) + " (slot owned by " + oldName + ")");
					return;
				}
			}

			LogMessage("Native index conflict (package): " + std::to_string(nativeIndex) + " keeps " + oldName + ", skips " + key);
			return;
		}

		FuncByIndex[nativeIndex] = func;
		NativeFuncNameByIndex[nativeIndex] = key;
		NativeIndexByFuncName[key] = nativeIndex;
	}
}

void RegisterLatentAction(int nativeIndex, LatentRunState latentAction)
{
	if (NativeFunctions::LatentActionByIndex.size() <= (size_t)nativeIndex) NativeFunctions::LatentActionByIndex.resize((size_t)nativeIndex + 1);
	NativeFunctions::LatentActionByIndex[nativeIndex] = latentAction;
	NativeFunctions::IndexForLatentAction[latentAction] = nativeIndex;
}
