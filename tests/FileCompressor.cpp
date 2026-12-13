#include "C2CleanMapsManager.h"
#include "FileCompressor.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;

static std::string Read(const fs::path& path)
{
	std::ifstream stream(path, std::ios::binary);

	return { std::istreambuf_iterator<char>(stream), { } };
}

static int Check()
{
	NC2Logic::SCleanMapGuid first{ }, second{ };
	NC2Logic::CCleanMapsManager::Tool_GenerateNewGuid(&first);
	NC2Logic::CCleanMapsManager::Tool_GenerateNewGuid(&second);

	if (!first.IsValid() || !second.IsValid() || first.IsEqualTo(second) ||
	    (first.bytes[7] >> 4) != 4 || (first.bytes[8] >> 6) != 2)
		return 1;

	NNetwork::CFileCompressor compressor;
	fs::create_directory("Maps");
	const char* input = "maps\\Test.sav";
	const char* source = "Maps/Test.sav";
	const char* archive = "Maps/Test.sav.c2p";

	for (const auto& data : { std::string(), std::string("abc\0xyz", 7), std::string(70000, 'A') })
	{
		std::ofstream(source, std::ios::binary) << data;
		std::ofstream(archive) << "older archive";

		if (compressor.CompressFile(input) != 0 || Read(source) != data)
			return 2;

		const auto packed = Read(archive);

		if (packed.size() < 28 || packed[20] != (data.size() > 65536 ? 1 : 0))
			return 3;

		std::ofstream(source) << "old save";

		if (data.size() > 65536)
		{
			// A zero run length makes the payload invalid after the temporary file opens.
			auto damaged = packed;
			damaged.back() = 0;
			std::ofstream(archive, std::ios::binary) << damaged;

			if (compressor.DecompressFile(archive) != 4 || Read(source) != "old save" || Read(archive) != damaged)
				return 4;

			std::ofstream(archive, std::ios::binary) << packed;
		}

		if (compressor.DecompressFile("maps\\Test.sav.C2P") != 0 || Read(source) != data || fs::exists(archive))
			return 5;
	}

	fs::create_directory(archive);

	if (compressor.CompressFile(input) == 0 || !fs::is_directory(archive))
		return 6;

	for (const auto& entry : fs::directory_iterator("Maps"))
	{
		if (entry.path() != archive && entry.path() != source)
			return 7;
	}

	return 0;
}

int main()
{
	const auto previous = fs::current_path();
	const auto root = fs::temp_directory_path() / ("ov-compressor-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

	if (!fs::create_directory(root))
		return 8;

	fs::current_path(root);
	const int result = Check();
	fs::current_path(previous);
	fs::remove_all(root);

	return result;
}