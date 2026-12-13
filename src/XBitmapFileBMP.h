#pragma once

#include <cstdint>

namespace NXBasics
{
	class CBitmap;
	class CFile;

	// Screenshots and map exports share the same 24-bit BMP stream.
	class CBitmapFileBMP
	{
	  public:
		CBitmapFileBMP();
		~CBitmapFileBMP();
		CBitmapFileBMP(const CBitmapFileBMP&) = delete;
		CBitmapFileBMP& operator=(const CBitmapFileBMP&) = delete;
		void WriteBitmap(const CBitmap* bitmap);
		void Open(std::int32_t width, std::int32_t height, const char* filename);
		void Close();

	  private:
		CFile* mFile;
		std::int32_t mRowsWritten;
		std::int32_t mWidth;
		std::int32_t mHeight;
	};

	static_assert(sizeof(CBitmapFileBMP) == (sizeof(void*) == 8 ? 24 : 16));
}