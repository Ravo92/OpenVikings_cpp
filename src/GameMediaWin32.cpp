#include "GameMedia.h"
#include "GameProfile.h"
#include "OriginalStrings.h"
#include "XCrtFileAccess.h"
#include <Windows.h>

namespace NRemaster::GameMedia
{
	bool IsPresent()
	{

		return FindCDDrive() != 0;
	}

	// Original functions: FUN_00402761 and FUN_00479c09.
	char FindCDDrive()
	{
		static_assert(sizeof(WIN32_FIND_DATAA) == 320);
		char path[260];
		char actualVolumeName[260]{ };
		WIN32_FIND_DATAA foundFile;

		for (char drive = 'c'; drive <= 'z'; ++drive)
		{
			NXBasics::Runtime_PrintString(path, OriginalStrings::CDDriveRootNameFormat, static_cast<int>(drive));

			if (::GetDriveTypeA(path) != DRIVE_CDROM)
				continue;

			if (!::GetVolumeInformationA(path, actualVolumeName, sizeof(actualVolumeName), nullptr, nullptr, nullptr, nullptr, 0))
				continue;

			if (NXBasics::Runtime_CompareStringsIgnoreCase(actualVolumeName, GetGameCDVolumeName()) != 0)
				continue;

			DWORD sectorsPerCluster = 0, bytesPerSector = 0, freeClusters = 0, totalClusters = 0;

			if (!::GetDiskFreeSpaceA(path, &sectorsPerCluster, &bytesPerSector, &freeClusters, &totalClusters))
				continue;
			// A matching volume with free clusters terminates the entire original scan.

			if (freeClusters != 0)
				return 0;

			NXBasics::Runtime_PrintString(path, OriginalStrings::CDDriveFileNameFormat, static_cast<int>(drive), OriginalStrings::GameCDMarkerFile);
			const HANDLE search = ::FindFirstFileA(path, &foundFile);

			if (search != INVALID_HANDLE_VALUE)
			{
				::FindClose(search);
				return drive;
			}
		}

		return 0;
	}
}