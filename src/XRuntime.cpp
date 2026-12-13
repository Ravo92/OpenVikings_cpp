#include "XRuntimePlatform.h"

#include <cerrno>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <list>
#include <mutex>
#include <new>

namespace NXBasics
{
	namespace
	{
		// Stable records retain the legacy pointer/EOF contract while FILE owns buffering.
		// Records are reused only after close, as in the original stream table.
		struct StreamStorage
		{
			std::mutex mutex;
			std::list<RuntimeFormatStream> records;

			~StreamStorage()
			{
				for (auto& stream : records)
				{
					if (stream.nativeFile != nullptr)
						std::fclose(stream.nativeFile);
				}
			}
		};

		// Keep the stream table alive until application exit callbacks have finished.
		StreamStorage gStreamStorage;

		RuntimeFormatStream* WrapStream(std::FILE* file)
		{
			if (file == nullptr)
				return nullptr;

			try
			{
				auto& storage = gStreamStorage;
				const std::lock_guard<std::mutex> lock(storage.mutex);

				for (auto& stream : storage.records)
				{
					if (stream.nativeFile == nullptr)
					{
						stream.nativeFile = file;
						stream.flags = 0;
						return &stream;
					}
				}

				storage.records.push_back({ file, { }, 0, { } });
				return &storage.records.back();
			}
			catch (const std::bad_alloc&)
			{
				std::fclose(file);
				errno = ENOMEM;

				return nullptr;
			}
		}

		std::FILE* NativeStream(RuntimeFormatStream* stream)
		{
			if (stream == nullptr || stream->nativeFile == nullptr)
			{
				errno = EBADF;
				return nullptr;
			}

			return stream->nativeFile;
		}

		void UpdateStreamStatus(RuntimeFormatStream* stream)
		{
			stream->flags = (std::feof(stream->nativeFile) ? 0x10u : 0u) | (std::ferror(stream->nativeFile) ? 0x20u : 0u);
		}
	}

	// FUN_004E6F4C: retain truncation and the masked-invalid integer result, without FPU state changes.
	std::int64_t Runtime_TruncateDoubleToInt64(double value)
	{
		if (!std::isfinite(value) || value < -0x1p63 || value >= 0x1p63)
			return INT64_MIN;

		return static_cast<std::int64_t>(value);
	}

	// Numeric sign reinterpretation used by native wrapping integer arithmetic.
	std::int32_t Runtime_TimeSigned32(std::uint32_t bits)
	{
		std::int32_t value;
		std::memcpy(&value, &bits, sizeof(value));

		return value;
	}

	std::uint64_t __stdcall Runtime_MultiplyUInt64(std::uint64_t first, std::uint64_t second)
	{

		return first * second;
	}

	void* Runtime_Allocate(std::size_t requestedBytes)
	{

		return Runtime_AllocateWithNewHandler(requestedBytes, 0);
	}

	void Runtime_Free(void* memory)
	{
		std::free(memory);
	}

	// FUN_004E5DDD: placement-construction callers require null on allocation failure.
	void* Runtime_AllocateWithNewHandler(std::size_t requestedBytes, std::int32_t useNewHandler)
	{
		for (;;)
		{
			void* allocation = std::malloc(requestedBytes == 0 ? 1u : requestedBytes);

			if (allocation != nullptr)
				return allocation;

			const auto handler = RuntimePlatform::AllocationFailureHandler(useNewHandler != 0);

			if (handler == nullptr || handler(requestedBytes) == 0)
			{

				return nullptr;
			}
		}
	}

	void* Runtime_AllocateWithNewHandler(std::size_t requestedBytes)
	{

		return Runtime_AllocateWithNewHandler(requestedBytes, 1);
	}

	void* Runtime_AllocateArrayWithNewHandler(std::size_t count, std::size_t elementSize, std::int32_t useNewHandler)
	{
		if (elementSize != 0 && count > SIZE_MAX / elementSize)
		{
			errno = ENOMEM;
			return nullptr;
		}

		return Runtime_AllocateWithNewHandler(count * elementSize, useNewHandler);
	}

	int Runtime_AtExit(RuntimeOnExitCallback callback)
	{

		return Runtime_RegisterOnExit(callback) != nullptr ? 0 : -1;
	}

	void Runtime_Abort()
	{
		std::abort();
	}

	int Runtime_RaiseSignal(std::int32_t signalNumber)
	{

		return std::raise(signalNumber);
	}

	void* Runtime_CopyMemory(void* destination, const void* source, std::size_t byteCount)
	{

		return std::memmove(destination, source, byteCount);
	}

	void* Runtime_MoveMemory(void* destination, const void* source, std::size_t byteCount)
	{

		return std::memmove(destination, source, byteCount);
	}

	void* Runtime_FillMemory(void* destination, std::int32_t value, std::size_t byteCount)
	{

		return std::memset(destination, value, byteCount);
	}

	std::int32_t Runtime_CompareMemory(const void* first, const void* second, std::size_t byteCount)
	{

		return std::memcmp(first, second, byteCount);
	}

	char* Runtime_CopyString(char* destination, const char* source)
	{

		return std::strcpy(destination, source);
	}

	std::uint32_t Runtime_StringLength(const char* text)
	{

		return static_cast<std::uint32_t>(std::strlen(text));
	}

	char* Runtime_FindLastCharacter(const char* text, std::int32_t character)
	{

		return const_cast<char*>(std::strrchr(text, character));
	}

	std::int32_t Runtime_ToLower(std::int32_t character)
	{

		return character >= 0 && character <= 255 ? std::tolower(character) : character;
	}

	bool Runtime_IsLetter(char character)
	{

		return std::isalpha(static_cast<unsigned char>(character)) != 0;
	}

	bool Runtime_IsDigit(char character)
	{

		return std::isdigit(static_cast<unsigned char>(character)) != 0;
	}

	bool Runtime_IsLetterOrNumber(char character)
	{

		return std::isalnum(static_cast<unsigned char>(character)) != 0;
	}

	bool Runtime_IsPropertyNameCharacter(char character)
	{

		return Runtime_IsLetterOrNumber(character) || character == '_';
	}

	std::int32_t Runtime_StringToInteger(const char* text)
	{

		return std::atoi(text);
	}

	std::int32_t Runtime_Atoi(const char* text)
	{

		return std::atoi(text);
	}

	double Runtime_StringToDouble(const char* text)
	{

		return std::strtod(text, nullptr);
	}

	std::int32_t Runtime_Rand()
	{

		return std::rand();
	}

	void Runtime_QuickSort(void* base, std::size_t count, std::size_t width, RuntimeSortCompare compare)
	{
		if (count > 1 && width != 0)
			std::qsort(base, count, width, compare);
	}

	// Existing callers use the legacy count-of-characters contract, with a separate terminator slot.
	std::int32_t Runtime_FormatString(char* destination, std::int32_t capacity, const char* format, va_list arguments)
	{
		if (destination == nullptr || format == nullptr || capacity < 0)
		{
			errno = EINVAL;
			return -1;
		}

		return RuntimePlatform::FormatString(destination, capacity, format, arguments);
	}

	std::int32_t Runtime_PrintString(char* destination, const char* format, ...)
	{
		va_list arguments;
		va_start(arguments, format);
		const auto result = std::vsprintf(destination, format, arguments);
		va_end(arguments);

		return result;
	}

	std::int32_t Runtime_PrintStringN(char* destination, std::uint32_t capacity, const char* format, ...)
	{
		va_list arguments;
		va_start(arguments, format);
		const auto result = capacity <= INT32_MAX ? Runtime_FormatString(destination, static_cast<std::int32_t>(capacity), format, arguments) : -1;
		va_end(arguments);

		return result;
	}

	int* Runtime_GetErrnoPointer()
	{

		return &errno;
	}

	char* Runtime_GetErrorText(std::int32_t errorCode)
	{

		return std::strerror(errorCode);
	}

	char* Runtime_GetEnvironmentVariableLocked(const char* name)
	{

		return std::getenv(name);
	}

	RuntimeFormatStream* Runtime_OpenStream(const char* fileName, const char* mode)
	{

		return WrapStream(RuntimePlatform::OpenStream(fileName, mode));
	}

	RuntimeFormatStream* Runtime_CreateTemporaryStream()
	{

		return WrapStream(RuntimePlatform::CreateTemporaryStream());
	}

	std::int32_t Runtime_CloseStream(RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return EOF;

		auto& storage = gStreamStorage;
		const std::lock_guard<std::mutex> lock(storage.mutex);
		stream->nativeFile = nullptr;

		return std::fclose(file);
	}

	std::int32_t Runtime_FlushStream(RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return EOF;

		const auto result = std::fflush(file);
		UpdateStreamStatus(stream);

		return result;
	}

	std::uint32_t Runtime_ReadStream(void* destination, std::uint32_t elementSize, std::uint32_t elementCount, RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return 0;

		const auto result = std::fread(destination, elementSize, elementCount, file);
		UpdateStreamStatus(stream);

		return static_cast<std::uint32_t>(result);
	}

	std::uint32_t Runtime_WriteStream(const void* data, std::uint32_t elementSize, std::uint32_t elementCount, RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return 0;

		const auto result = std::fwrite(data, elementSize, elementCount, file);
		UpdateStreamStatus(stream);

		return static_cast<std::uint32_t>(result);
	}

	std::int32_t Runtime_ReadStreamCharacter(RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return EOF;

		const auto result = std::fgetc(file);
		UpdateStreamStatus(stream);

		return result;
	}

	std::int32_t Runtime_WriteStreamCharacter(std::int32_t character, RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return EOF;

		const auto result = std::fputc(character, file);
		UpdateStreamStatus(stream);

		return result;
	}

	std::int32_t Runtime_SeekStream(RuntimeFormatStream* stream, std::int32_t offset, std::uint32_t origin)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return -1;

		const auto result = std::fseek(file, offset, static_cast<int>(origin));
		UpdateStreamStatus(stream);

		return result;
	}

	std::int32_t Runtime_TellStream(RuntimeFormatStream* stream)
	{
		const auto file = NativeStream(stream);

		return file == nullptr ? -1 : std::ftell(file);
	}

	std::int32_t Runtime_PrintStream(RuntimeFormatStream* stream, const char* format, ...)
	{
		const auto file = NativeStream(stream);

		if (file == nullptr)
			return -1;

		va_list arguments;
		va_start(arguments, format);
		const auto result = std::vfprintf(file, format, arguments);
		va_end(arguments);
		UpdateStreamStatus(stream);

		return result;
	}
}