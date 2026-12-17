#include "XBitmap.h"
#include "XBitmapFileBMP.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	int WriteBands(const char* path)
	{
		NXBasics::CBitmap image(4, 4, 2);
		image.Fill(0xff000000u);
		NXBasics::CBitmap band(&image, 1, 1, 2, 2);
		band.Draw_SetPixel(0, 0, 0xff112233u);
		band.Draw_SetPixel(1, 0, 0xff445566u);
		band.Draw_SetPixel(0, 1, 0xff778899u);
		band.Draw_SetPixel(1, 1, 0xffaabbccu);

		{
			NXBasics::CBitmapFileBMP writer;
			writer.Open(INT32_MAX, INT32_MAX, path);

			if (std::filesystem::exists(path))
				return 2;

			writer.Open(2, 3, path);
			writer.WriteBitmap(nullptr);
			writer.WriteBitmap(&image);
			writer.WriteBitmap(&band);
			band.Fill(0xff334455u);
			writer.WriteBitmap(&band);
			writer.WriteBitmap(&band);
		}

		std::ifstream stream(path, std::ios::binary);
		const std::vector<unsigned char> bytes(std::istreambuf_iterator<char>(stream), { });

		if (bytes.size() != 78 || bytes[0] != 'B' || bytes[1] != 'M' || bytes[2] != 78 || bytes[10] != 54 ||
		    bytes[18] != 2 || bytes[22] != 3 || bytes[28] != 24 || bytes[34] != 24)
			return 3;

		// Bottom row first. Each pair of BGR triples has two bytes of padding.
		const unsigned char expected[] = {
			0x99, 0x88, 0x77, 0xcc, 0xbb, 0xaa, 0, 0,
			0x33, 0x22, 0x11, 0x66, 0x55, 0x44, 0, 0,
			0x55, 0x44, 0x33, 0x55, 0x44, 0x33, 0, 0
		};

		return std::equal(std::begin(expected), std::end(expected), bytes.begin() + 54) ? 0 : 4;
	}
}

int main()
{
	namespace fs = std::filesystem;
	const fs::path directory = "ov-bmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());

	if (!fs::create_directory(directory))
		return 1;

	const auto path = directory / "export.bmp";
	const int result = WriteBands(path.string().c_str());
	fs::remove(path);
	fs::remove(directory);

	return result;
}