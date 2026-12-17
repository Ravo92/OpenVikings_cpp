#include "GameMedia.h"
#include "C2GameMapIO.h"
#include "MasterPropertyManager.h"
#include "XFile.h"
#include "XSystemManager.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace
{
	namespace fs = std::filesystem;
	using namespace NRemaster::GameMedia;

	void WriteEntry(const fs::path& path, std::string_view name, std::string_view data)
	{
		std::ofstream out(path, std::ios::binary);
		const auto length = static_cast<std::uint32_t>(name.size());
		const std::uint32_t header[] = { 0, 0, 1, length };
		const std::uint32_t entry[] = { static_cast<std::uint32_t>(sizeof(header) + length + 2 * sizeof(std::uint32_t)), static_cast<std::uint32_t>(data.size()) };
		out.write(reinterpret_cast<const char*>(header), sizeof(header));
		out.write(name.data(), name.size());
		out.write(reinterpret_cast<const char*>(entry), sizeof(entry));
		out.write(data.data(), data.size());
	}

	void WriteLibrary(const fs::path& path, char id)
	{
		WriteEntry(path, "a.txt", std::string_view(&id, 1));
	}

	char ReadSource()
	{
		NXBasics::CFile file("a.txt", false);
		char id = 0;

		if (file.OpenForReading(false, true))
			file.Read(&id, 1);

		return id;
	}

	int Check()
	{
		NXBasics::CXBSystemManager system;
		NMasterPropertyManager::CPropertyManager properties;
		fs::create_directories("DataX/Libs");
		WriteLibrary("DataX/Libs/data0001.lib", 'A');
		WriteLibrary("DataX/Libs/data0002.lib", 'B');

		properties.Property_Add("use_data_file_1", false, 0, "missing.lib");
		MountArchives(properties);
		const bool defaultOrder = HasMountedArchives() && ReadSource() == 'B';
		UnmountArchives();

		if (!defaultOrder || HasMountedArchives() || ReadSource())
			return 1;

		// A temporary map stays registered when the base installation is unmounted.
		WriteLibrary("preview.c2m", 'P');
		{
			auto preview = NXBasics::MountArchive("preview.c2m");

			if (!preview || ReadSource() != 'P')
				return 4;

			MountArchives(properties);
			UnmountArchives();

			if (HasMountedArchives() || ReadSource() != 'P')
				return 5;
		}

		if (ReadSource())
			return 6;

		// This archive has an INI file but no map size. No world is created.
		WriteEntry("broken.c2m", "currentusermap\\map.ini", "[logiccontrol]\r\nversion 1\r\n");

		for (int attempt = 0; attempt < 8; ++attempt)
		{
			if (NC2Logic::GameIO_Cleanmap_LoadX(nullptr, "broken.c2m", false, true, false))
				return 7;

			if (NXBasics::CFile::FileSystem_Tool_FileExists("currentusermap\\map.ini", true))
				return 8;

			const auto reopened = NXBasics::MountArchive("preview.c2m");

			if (!reopened || ReadSource() != 'P')
				return 9;
		}

		fs::remove("broken.c2m");
		fs::remove("preview.c2m");

		using NXBasics::CFile;
		fs::create_directory("map");
		std::ofstream("map/map.ini") << "[logiccontrol]\nversion 1\n";
		{
			const NXBasics::ScopedSystemPath original("$maproot$", "previous");

			if (!original || NC2Logic::GameIO_Cleanmap_LoadX("map", nullptr, false, false, false))
				return 10;

			const auto slot = CFile::FileSystem_SystemPathName_GetId("$maproot$");

			if (slot < 0 || std::strcmp(CFile::mStaticVars.systemPathNames[slot].replacementPath, "previous") != 0)
				return 11;
		}

		if (CFile::FileSystem_SystemPathName_GetId("$maproot$") != -1)
			return 12;

		// More configured libraries than slots must still honor patch priority.

		for (int index = 0; index < 10; ++index)
		{
			const auto name = "custom" + std::to_string(index) + ".lib";
			WriteLibrary(name, static_cast<char>('0' + index));
			const auto key = "use_data_file_" + std::to_string(index);
			properties.Property_Add(key.c_str(), false, 0, name.c_str());
		}

		MountArchives(properties);
		const bool customOrder = HasMountedArchives() && ReadSource() == '9';
		UnmountArchives();

		return customOrder && !HasMountedArchives() && !ReadSource() ? 0 : 2;
	}
}

int main()
{
	const auto previous = fs::current_path();
	const auto root = fs::temp_directory_path() / ("ov-media-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

	if (!fs::create_directory(root))
		return 3;

	fs::current_path(root);
	const int result = Check();
	fs::current_path(previous);
	fs::remove_all(root);

	return result;
}