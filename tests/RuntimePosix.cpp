#include "XDirectoryScanner.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace
{
	int exitSequence = 0;

	void Check(bool condition)
	{
		if (!condition)
			std::abort();
	}
}

int main()
{
	using namespace NXBasics;
	// Native registrations must interleave correctly with standard exit handlers.
	Check(Runtime_AtExit([]
	                     {
		                     Check(exitSequence == 2);

		                     return 0;
	                     }) == 0);
	Check(std::atexit([]
	                  {
		                  Check(exitSequence == 1);
		                  ++exitSequence;
	                  }) == 0);
	Check(Runtime_AtExit([]
	                     {
		                     Check(exitSequence == 0);
		                     ++exitSequence;

		                     return 0;
	                     }) == 0);

	const auto previousMode = Runtime_SetNewHandlerMode(0);
	const auto previousHandler = Runtime_SetNewHandler([](std::size_t) -> int
	                                                   {
		                                                   std::abort();
	                                                   });
	void* zeroSize = Runtime_Allocate(0);
	Check(zeroSize != nullptr);
	Runtime_Free(zeroSize);
	Check(Runtime_AllocateArrayWithNewHandler(SIZE_MAX, 2) == nullptr && errno == ENOMEM);
	Runtime_SetNewHandler(previousHandler);
	Check(Runtime_SetNewHandlerMode(previousMode) == 0);

	auto* temporary = Runtime_CreateTemporaryStream();
	Check(temporary && Runtime_WriteStreamCharacter('X', temporary) == 'X');
	Check(Runtime_SeekStream(temporary, 0, SEEK_SET) == 0);
	Check(Runtime_ReadStreamCharacter(temporary) == 'X');
	Check(Runtime_CloseStream(temporary) == 0);

	char root[] = "/tmp/openvikings-runtime-XXXXXX";
	Check(::mkdtemp(root) != nullptr);
	const auto folder = std::string(root) + "\\Assets";
	const auto lookup = std::string(root) + "\\ASSETS";
	const auto file = folder + "\\Level.DAT";
	const auto alias = lookup + "\\level.dat";
	Check(Runtime_CreateDirectory(folder.c_str()) == 0);

	const auto fd = Runtime_Open(file.c_str(), 0x8301, 0x180);
	Check(fd >= 0);
	Check(Runtime_Write(fd, "abc", 3) == 3);
	Check(Runtime_GetFileSize(fd) == 3);
	Check(Runtime_Close(fd) == 0);

	auto* stream = Runtime_OpenStream(alias.c_str(), "rb");
	Check(stream && Runtime_ReadStreamCharacter(stream) == 'a');
	Check(Runtime_SeekStream(stream, 0, SEEK_END) == 0);
	Check(Runtime_ReadStreamCharacter(stream) == EOF && (stream->flags & 0x10));
	Check(Runtime_CloseStream(stream) == 0);

	RuntimeFindData entry{ };
	const auto search = Runtime_FindFirst(alias.c_str(), &entry);
	Check(search != -1 && entry.size == 3 && std::strcmp(entry.name, "Level.DAT") == 0);
	Check(Runtime_FindNext(search, &entry) == -1);
	Check(Runtime_FindClose(search) == 0);

	Check(DirectoryScanner_GetNumberOfMatchingFiles(root, nullptr, true) == 1);
	SDirectoryScannerState scanner;
	DirectoryScanner_Initialize(&scanner);
	Check(DirectoryScanner_GetFirstMatchingFile(&scanner, lookup.c_str(), "dat", false));
	Check(DirectoryScanner_GetCurrentNamePtr(&scanner) == lookup + "\\Level.DAT");
	Check(!DirectoryScanner_GetNextMatchingFile(&scanner));
	Check(scanner.searchHandle == -1);
	DirectoryScanner_Destroy(&scanner);

	const auto renamed = lookup + "\\save.tmp";
	Check(Runtime_RenameFile(alias.c_str(), renamed.c_str()) == 0);
	Check(Runtime_RemoveFile(renamed.c_str()) == 0);
	Check(std::filesystem::remove_all(root) == 2);

	char text[5] = "----";
	Check(Runtime_PrintStringN(text, 3, "%s", "xyz") == 3);
	Check(std::strcmp(text, "xyz-") == 0);
	Check(Runtime_PrintStringN(text, 3, "%s", "abcd") == -1);
	Check(std::strcmp(text, "abc-") == 0);

	return 0;
}