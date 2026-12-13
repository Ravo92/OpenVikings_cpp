#include "RemasterCrashDumps.h"
#include "RemasterLog.h"
#include "XCrtFileAccess.h"
#include "XDiagnostics.h"
#include "XSystemManager.h"

#include <cstdarg>
#include <cstdio>

namespace NXBasics
{
	namespace
	{
		void ReportFallback(const char* label, const char* message)
		{
			char line[544]{ };
			std::snprintf(line, sizeof(line), "NXBasics: %s: %s\n", label, message);
			NRemaster::Logging::ReportError(line);
		}
	}

	// Original function: FUN_00406935
	void __cdecl ReportFatalError(const char* format, ...)
	{
		char buffer[500]{ };

		va_list arguments;
		va_start(arguments, format);
		Runtime_FormatString(buffer, 499, format, arguments);
		va_end(arguments);

		const auto callback = CXBSystemManager::sFatalErrorFunctionPtr;

		NRemaster::CrashDumps::WriteFatalError(buffer);

		if (callback != nullptr)
		{
			callback(buffer);

			return;
		}

		ReportFallback("FATAL ERROR", buffer);

		Runtime_Abort();
	}

	// Original function: FUN_00406995
	void __cdecl ReportWarning(const char* format, ...)
	{
		char buffer[500]{ };

		va_list arguments;
		va_start(arguments, format);
		Runtime_FormatString(buffer, 499, format, arguments);
		va_end(arguments);

		const auto callback = CXBSystemManager::sWarningErrorFunctionPtr;

		if (callback != nullptr)
		{
			callback(buffer);

			return;
		}

		ReportFallback("WARNING", buffer);
	}
}