#include "OriginalStrings.h"
#include "XCrtFileAccess.h"
#include "XDiagnostics.h"
#include "XFile.h"
#include "XFileAccess.h"

#include <cstdarg>
#include <cstring>
#include <new>

namespace NXBasics
{
	// Original function: FUN_0040665d
	// Mac symbol: NXBasics::CSimpleFileLibrary::CSimpleFileLibrary(char const*).
	static bool ReadArchive(SArchiveState& state, const char* fileName)
	{
		void* fileStorage = Runtime_AllocateWithNewHandler(sizeof(CFile), 1);

		if (fileStorage == nullptr)
			return false;

		state.archiveFile = ::new (fileStorage) CFile(fileName, true);
		const auto descriptor = SFileAccess::Descriptor(*state.archiveFile);

		if (descriptor == -1)
			return false;

		const auto archiveSize = File_GetSize(state.archiveFile);

		if (archiveSize < 12u || archiveSize == UINT32_MAX)
			return false;

		std::uint32_t remaining = archiveSize;
		const auto read = [descriptor, &remaining](void* data, std::uint32_t bytes) -> bool
		{
			if (bytes > remaining || bytes > INT32_MAX || (bytes != 0 && Runtime_Read(static_cast<std::uint32_t>(descriptor), data, bytes) != static_cast<std::int32_t>(bytes)))
				return false;

			remaining -= bytes;

			return true;
		};
		std::uint32_t ignoredHeader = 0, directoryCount = 0, fileCount = 0;

		if (!read(&ignoredHeader, 4) || !read(&directoryCount, 4) || !read(&fileCount, 4))
			return false;

		if (directoryCount > remaining / 8u || fileCount > (remaining - directoryCount * 8u) / 12u)
			return false;

		if (directoryCount != 0)
		{
			state.directoryEntries = static_cast<SArchiveDirectoryEntry*>(Runtime_AllocateArrayWithNewHandler(directoryCount, sizeof(SArchiveDirectoryEntry)));

			if (state.directoryEntries == nullptr)
				return false;

			std::memset(state.directoryEntries, 0, directoryCount * sizeof(SArchiveDirectoryEntry));
		}

		if (fileCount != 0)
		{
			state.entries = static_cast<SArchiveFileEntry*>(Runtime_AllocateArrayWithNewHandler(fileCount, sizeof(SArchiveFileEntry)));

			if (state.entries == nullptr)
				return false;

			std::memset(state.entries, 0, fileCount * sizeof(SArchiveFileEntry));
		}

		for (std::uint32_t i = 0; i < directoryCount; ++i)
		{
			std::uint32_t nameLength = 0;

			if (!read(&nameLength, 4) || remaining < 4 || nameLength > remaining - 4u || nameLength == UINT32_MAX)
				return false;

			auto& entry = *::new (state.directoryEntries + i) SArchiveDirectoryEntry{ };
			entry.name = static_cast<char*>(Runtime_AllocateWithNewHandler(nameLength + 1u, 1));

			if (entry.name == nullptr)
				return false;

			++state.directoryEntryCount;
			entry.name[nameLength] = '\0';

			if (!read(entry.name, nameLength) || !read(&entry.value, 4))
				return false;
		}

		for (std::uint32_t i = 0; i < fileCount; ++i)
		{
			std::uint32_t nameLength = 0;

			if (!read(&nameLength, 4) || remaining < 8 || nameLength > remaining - 8u || nameLength == UINT32_MAX)
				return false;

			auto& entry = *::new (state.entries + i) SArchiveFileEntry{ };
			entry.name = static_cast<char*>(Runtime_AllocateWithNewHandler(nameLength + 1u, 1));

			if (entry.name == nullptr)
				return false;

			++state.entryCount;
			entry.name[nameLength] = '\0';

			if (!read(entry.name, nameLength) || !read(&entry.fileOffset, 4) || !read(&entry.fileSize, 4) || entry.fileOffset > archiveSize || entry.fileSize > archiveSize - entry.fileOffset)
				return false;

			entry.nameCheck = Archive_CalculateNameCheck(entry.name);
		}

		return true;
	}

	// Original function: FUN_004067d7
	// Mac symbol: NXBasics::CSimpleFileLibrary::~CSimpleFileLibrary().
	void ArchiveDeleter::operator()(SArchiveState* state) const noexcept
	{
		CFile::FileSystem_FileLibrary_Remove(state);

		for (std::uint32_t index = 0; index < state->entryCount; ++index)
		{
			Runtime_Free(state->entries[index].name);
		}

		Runtime_Free(state->entries);

		for (std::uint32_t index = 0; index < state->directoryEntryCount; ++index)
		{
			Runtime_Free(state->directoryEntries[index].name);
		}

		Runtime_Free(state->directoryEntries);

		CFile* archiveFile = state->archiveFile;

		if (archiveFile != nullptr)
		{
			archiveFile->~CFile();
			Runtime_Free(archiveFile);
		}

		Runtime_Free(state);
	}

	MountedArchive MountArchive(const char* path)
	{
		if (!path || !*path || !CFile::FileSystem_Tool_FileExists(path, false))
			return { };

		auto* storage = Runtime_AllocateWithNewHandler(sizeof(SArchiveState));

		if (!storage)
			return { };

		MountedArchive archive(::new (storage) SArchiveState{ });

		if (!ReadArchive(*archive, path))
		{
			archive.reset();
			ReportFatalError("NXBasics::CSimpleFileLibrary: invalid, truncated or unavailable archive");
			return { };
		}

		if (CFile::FileSystem_FileLibrary_Add(archive.get()) < 0)
			return { };

		return archive;
	}

	ScopedSystemPath::ScopedSystemPath(const char* name, const char* path)
	{
		if (!name || !path)
		{

			return;
		}

		const auto previous = CFile::FileSystem_SystemPathName_GetId(name);

		if (previous >= 0)
			mPrevious = CFile::mStaticVars.systemPathNames[previous];

		mSlot = CFile::FileSystem_SystemPathName_Set(name, path);
	}

	ScopedSystemPath::~ScopedSystemPath()
	{
		if (mSlot >= 0)
			CFile::mStaticVars.systemPathNames[mSlot] = mPrevious;
	}

	// Original function: FUN_00405d8b
	CFile::CFile(const char* fileName, bool openForReading)
	{
		static_assert(offsetof(CFile, mDescriptor) == sizeof(void*));
		static_assert(offsetof(CFile, mFileName) == sizeof(void*) + 4);
		static_assert(offsetof(CFile, mArchiveIndex) == sizeof(void*) + 264);
		File_Initialize(this, fileName, openForReading);
	}

	// Original function: FUN_00405eb8; dynamic CFile allocations use the reconstructed runtime heap.
	void* CFile::Delete(std::uint32_t flags)
	{
		auto* result = this;
		this->~CFile();

		if ((flags & 1u) != 0)
			Runtime_Free(result);

		return result;
	}

	// Original function: FUN_00405eda.
	CFile::~CFile()
	{
		Close();
	}

	// Original function: FUN_00405ee5
	bool CFile::OpenForReading(bool reportErrors, bool searchPaths)
	{

		return File_OpenForReading(this, reportErrors, searchPaths);
	}

	// Original function: FUN_004060ca
	bool CFile::OpenForWriting(bool reportError)
	{
		Close();

		mDescriptor = NXBasics::Runtime_Open(mFileName, 0x8301, 0x180);

		if (mDescriptor != -1)
		{
			return true;
		}

		if (reportError)
		{
			const auto errorForText = *Runtime_GetErrnoPointer();
			const auto errorText = NXBasics::Runtime_GetErrorText(errorForText);

			// Read errno again after obtaining its description.
			const auto currentError = *Runtime_GetErrnoPointer();

			NXBasics::ReportFatalError(OriginalStrings::FileOpenForWritingError, mFileName, currentError, errorText);
		}

		return false;
	}

	// Original function: FUN_00406126
	void CFile::Close()
	{
		File_Close(this);
	}

	// Original function: FUN_00406170
	void CFile::Read(void* destination, std::uint32_t byteCount)
	{
		File_Read(this, destination, byteCount);
	}

	// Original function: FUN_004061bc
	void CFile::Write(const void* data, std::uint32_t byteCount)
	{
		File_Write(this, data, byteCount);
	}

	// Original function: FUN_00406208; copy the byte verbatim without boolean normalization.
	void CFile::ReadFlag(std::uint8_t* destination)
	{
		Read(destination, 1);
	}

	// Original function: FUN_0040625C.
	void CFile::WriteTrueFlag()
	{
		const std::uint8_t value = 1;
		Write(&value, 1);
	}

	// Original function: FUN_00406271.
	void CFile::WriteFalseFlag()
	{
		const std::uint8_t value = 0;
		Write(&value, 1);
	}

	// Original function: FUN_00406216; variadic member uses the x86 cdecl convention.
	void __cdecl CFile::WriteString(const char* format, ...)
	{
		char text[1000];
		va_list arguments;
		va_start(arguments, format);
		Runtime_FormatString(text, 999, format, arguments);
		va_end(arguments);
		text[999] = '\0';
		Write(text, Runtime_StringLength(text));
	}

	// Original function: FUN_00406286
	void CFile::SeekToPosition(std::uint32_t position)
	{
		File_SeekToPosition(this, position);
	}

	// Original function: FUN_004062ee
	std::uint32_t CFile::GetPosition() const
	{

		return File_GetPosition(this);
	}

	// Original function: FUN_0040635a
	std::uint32_t CFile::GetSize() const
	{

		return File_GetSize(this);
	}

	// Original function: FUN_004063e4
	void CFile::FileSystem_Initialize()
	{
		std::memset(&mStaticVars, 0, sizeof(mStaticVars));
	}

	// Original function: FUN_004063f9
	std::int32_t CFile::FileSystem_SystemPathName_Set(const char* systemPathName, const char* replacementPath)
	{
		// Remaster: reject oversized mappings before changing an existing record.

		if (systemPathName == nullptr || replacementPath == nullptr || std::strlen(systemPathName) >= sizeof(mStaticVars.systemPathNames[0].systemPathName) || std::strlen(replacementPath) >= sizeof(mStaticVars.systemPathNames[0].replacementPath))
			return -1;

		const std::int32_t existingIndex = FileSystem_SystemPathName_GetId(systemPathName);

		if (existingIndex != -1)
		{
			std::strcpy(mStaticVars.systemPathNames[existingIndex].replacementPath, replacementPath);
			return existingIndex;
		}

		for (std::uint32_t index = 0; index < 5; ++index)
		{
			auto& record = mStaticVars.systemPathNames[index];

			if (record.enabled != 0)
			{
				continue;
			}

			// Both strings have been validated against their destination capacities.
			std::strcpy(record.systemPathName, systemPathName);
			std::strcpy(record.replacementPath, replacementPath);
			record.nameLength = static_cast<std::uint32_t>(std::strlen(systemPathName));
			record.enabled = 1;

			return static_cast<std::int32_t>(index);
		}

		return -1;
	}

	// Original function: FUN_0040648a
	bool CFile::FileSystem_SystemPathName_Clear(const char* systemPathName)
	{
		const std::int32_t index = FileSystem_SystemPathName_GetId(systemPathName);

		if (index == -1)
		{
			return false;
		}

		// The original retains the strings and cached length.
		mStaticVars.systemPathNames[index].enabled = 0;

		return true;
	}

	// Original function: FUN_004064ac
	std::int32_t CFile::FileSystem_SystemPathName_GetId(const char* systemPathName)
	{
		for (std::int32_t index = 0; index < 5; ++index)
		{
			const auto& record = mStaticVars.systemPathNames[index];

			if (record.enabled == 0)
			{
				continue;
			}

			if (Runtime_CompareStringsIgnoreCase(record.systemPathName, systemPathName) == 0)
			{
				return index;
			}
		}

		return -1;
	}

	// Original function: FUN_004064e4
	std::int32_t CFile::FileSystem_FileLibrary_Add(SArchiveState* fileLibrary)
	{
		if (fileLibrary == nullptr)
		{
			return -1;
		}

		for (std::int32_t index = 0; index < 5; ++index)
		{
			if (mStaticVars.fileLibraries[index] == nullptr)
			{
				// The original does not reject duplicate registrations.
				mStaticVars.fileLibraries[index] = fileLibrary;
				return index;
			}
		}

		return -1;
	}

	// Original function: FUN_00406510
	std::int32_t CFile::FileSystem_FileLibrary_Remove(SArchiveState* fileLibrary)
	{
		if (!fileLibrary || !fileLibrary->archiveFile)
		{
			return -1;
		}

		for (std::int32_t index = 0; index < 5; ++index)
		{
			if (mStaticVars.fileLibraries[index] == fileLibrary)
			{
				mStaticVars.fileLibraries[index] = nullptr;
				return index;
			}
		}

		return -1;
	}

	// Original function: FUN_00406542
	bool CFile::FileSystem_Tool_GetRealFilename(const char* fileName, char* destination)
	{
		CFile file(fileName, false);

		if (!File_OpenForReading(&file, false, true))
		{
			return false;
		}

		const auto* resolvedName = file.mFileName;
		std::strcpy(destination, resolvedName);

		return true;
	}

	// Original function: FUN_0040659c
	bool CFile::FileSystem_Tool_FileExists(const char* fileName, bool searchPaths)
	{
		CFile file(fileName, false);

		return File_OpenForReading(&file, false, searchPaths);
	}

	// Original function: FUN_004065e2
	void CFile::FileSystem_Tool_CreateDirectory(const char* path)
	{
		if (std::strchr(path, '\\') != nullptr)
		{
			std::uint32_t separatorNumber = 1;

			for (;;)
			{
				char partialPath[260];
				std::strcpy(partialPath, path);

				char* separator = partialPath;

				for (std::uint32_t index = 0; index < separatorNumber; ++index)
				{
					separator = std::strchr(separator + 1, '\\');

					if (separator == nullptr)
					{
						break;
					}
				}

				if (separator == nullptr)
				{
					break;
				}

				*separator = '\0';
				Runtime_CreateDirectory(partialPath);
				++separatorNumber;
			}
		}

		Runtime_CreateDirectory(path);
	}

	// Original function: FUN_004e5e48
	void CFile::operator delete(void* allocation) noexcept
	{
		Runtime_Free(allocation);
	}
}