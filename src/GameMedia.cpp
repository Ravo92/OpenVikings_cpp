#include "GameMedia.h"
#include "MasterPropertyManager.h"
#include "XFile.h"
#include "XCrtFileAccess.h"

#include <type_traits>

namespace NRemaster::GameMedia
{
	namespace
	{
		NXBasics::MountedArchive gameArchives[std::extent_v<decltype(NXBasics::SFileStaticVars::fileLibraries)>];

		bool Mount(const char* path)
		{
			for (auto& owner : gameArchives)
			{
				if (!owner)
				{
					owner = NXBasics::MountArchive(path);
					return owner != nullptr;
				}
			}

			return false;
		}
	}

	void MountArchives(NMasterPropertyManager::CPropertyManager& properties)
	{
		// Lookup uses registration order. Higher numbered patches take precedence.
		char name[32];
		bool configured = false;

		for (int index = 9; index >= 0; --index)
		{
			NXBasics::Runtime_PrintString(name, "use_data_file_%d", index);

			if (Mount(properties.Property_GetStringValuePtr(name)))
				configured = true;
		}

		if (configured)
		{

			return;
		}

		for (int index = 10; index >= 1; --index)
		{
			NXBasics::Runtime_PrintString(name, "datax\\libs\\data%04d.lib", index);
			Mount(name);
		}
	}

	void UnmountArchives()
	{
		for (auto& archive : gameArchives)
		{
			archive.reset();
		}
	}

	bool HasMountedArchives()
	{
		for (const auto& archive : gameArchives)
		{
			if (archive)
				return true;
		}

		return false;
	}

#ifndef _WIN32
	bool IsPresent()
	{

		return HasMountedArchives();
	}
#endif
}