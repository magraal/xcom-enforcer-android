#pragma once

#ifdef WIN32
#ifndef WINVER
#define WINVER 0x0A00 // Windows 10
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#define NOMINMAX
#endif
#include <WinSock2.h>
#include <Windows.h>
#undef PlaySound
#undef DrawText
#undef FindWindow
#undef MessageBox
#endif

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include "Utils/Array.h"
#include "Utils/Exception.h"

// TODO: if we eventually support big endian platforms, these need to be implemented properly
#define BSWAP16(i) i
#define BSWAP32(i) i
#define BSWAP64(i) i

#if (defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))) || ((defined(__i386__) || defined(__x86_64__) || defined(__e2k__)) && defined(__SSE2__))
#define USE_SSE2
#else
#define NOSSE
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
// 64-bit ARM has the full NEON set this code needs (FMA, div, sqrt, vmaxv).
#define USE_NEON
#elif defined(__ARM_NEON) || defined(_M_ARM64)
// 32-bit ARM (armeabi-v7a) has NEON but lacks vfmaq/vdivq/vsqrtq/vmaxvq.
// Use the scalar path there so the 32-bit build compiles and runs.
#define NONEON
#else
#define NONEON
#endif
