#pragma once

#include "XCrtFileAccess.h"

namespace NXBasics::RuntimePlatform
{
	// Return a handler only when malloc has not already invoked one.
	RuntimeNewHandler AllocationFailureHandler(bool requested);
	std::int32_t FormatString(char* destination, std::int32_t capacity, const char* format, va_list arguments);

	// Ownership of a successfully opened FILE transfers to the shared stream table.
	std::FILE* OpenStream(const char* fileName, const char* mode);
	std::FILE* CreateTemporaryStream();
}