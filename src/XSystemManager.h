#pragma once

#include <cstddef>
#include <cstdint>
#include <new>

namespace NXBasics
{
	class CXBSystemManager
	{
	  public:
		CXBSystemManager();

		~CXBSystemManager();

		static void* operator new(std::size_t size);
		static void* operator new(std::size_t size, const std::nothrow_t&) noexcept;
		static void operator delete(void* allocation) noexcept;
		static void operator delete(void* allocation, const std::nothrow_t&) noexcept;

		// Original data: 005106d8; Mac: CXBSystemManager::sTheObjectPtr.
		inline static CXBSystemManager* sTheObjectPtr = nullptr;
		// Original data: 005106dc; Mac: CXBSystemManager::sPalettePtr.
		inline static void* sPalettePtr = nullptr;

		using DiagnosticCallback = void(__cdecl*)(const char* message);
		using AssertCallback = void(__cdecl*)(const char* message, const char* sourceFile, std::int32_t line);
		inline static DiagnosticCallback sFatalErrorFunctionPtr = nullptr;   // 005106e8
		inline static DiagnosticCallback sWarningErrorFunctionPtr = nullptr; // 005106ec
		inline static AssertCallback sAssertFunctionPtr = nullptr;           // 005106f0
	};

	static_assert(sizeof(CXBSystemManager) == 1, "CXBSystemManager requires the original empty x86 layout");
}
