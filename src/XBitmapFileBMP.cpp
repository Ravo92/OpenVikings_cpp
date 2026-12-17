#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "XBitmap.h"
#include "XBitmapFileBMP.h"
#include "XCrtFileAccess.h"
#include "XFile.h"

#include <cstring>
#include <new>

namespace NXBasics
{
	namespace
	{
		// Each row contains BGR triples followed by padding to a four-byte boundary.
		std::uint64_t RowBytes(std::uint32_t width)
		{

			return (3ull * width + 3) & ~3ull;
		}
	}

	// Original function: FUN_004984eb.
	CBitmapFileBMP::CBitmapFileBMP() : mFile(nullptr), mRowsWritten(0), mWidth(0), mHeight(0)
	{
		static_assert(offsetof(CBitmapFileBMP, mFile) == 0);
		static_assert(offsetof(CBitmapFileBMP, mRowsWritten) == sizeof(void*));
		static_assert(offsetof(CBitmapFileBMP, mWidth) == sizeof(void*) + 4);
		static_assert(offsetof(CBitmapFileBMP, mHeight) == sizeof(void*) + 8);
	}

	CBitmapFileBMP::~CBitmapFileBMP()
	{
		Close();
	}

	// Original function: FUN_004984fc. Bands arrive bottom first and may extend past the last row.
	void CBitmapFileBMP::WriteBitmap(const CBitmap* bitmap)
	{
		if (!mFile || !bitmap || bitmap->GetDepth() != 2 || bitmap->GetRectangle().width != mWidth || mRowsWritten >= mHeight)
			return;

		const auto* first = static_cast<const std::uint8_t*>(bitmap->GetUnclippedPixelPtr(0, 0));

		if (!first)
			return;

		const auto rowBytes = static_cast<std::uint32_t>(RowBytes(mWidth));
		RuntimeBuffer<std::uint8_t> row(static_cast<std::uint8_t*>(Runtime_Allocate(rowBytes)));

		if (!row)
		{

			return;
		}

		std::memset(row.get(), 0, rowBytes);

		for (auto y = bitmap->GetRectangle().height - 1; y >= 0 && mRowsWritten < mHeight; --y)
		{
			const auto* pixels = first + static_cast<std::size_t>(y) * bitmap->GetRowByteCount();

			for (std::size_t x = 0; x < static_cast<std::size_t>(mWidth); ++x)
			{
				std::memcpy(row.get() + x * 3, pixels + x * 4, 3);
			}

			mFile->Write(row.get(), rowBytes);
			++mRowsWritten;
		}
	}

	// Original function: FUN_004985c1.
	void CBitmapFileBMP::Open(std::int32_t width, std::int32_t height, const char* filename)
	{
		using namespace NC2Lifetime;
		Close();

		if (!filename || !*filename || width <= 0 || height <= 0)
			return;

		const auto imageSize = RowBytes(width) * height;

		if (imageSize > UINT32_MAX - 54u)
			return;

		const auto imageBytes = static_cast<std::uint32_t>(imageSize);
		mRowsWritten = 0;
		mWidth = width;
		mHeight = height;
		std::byte info[40]{ };
		Write<std::uint32_t>(info, NC2Layout::BitmapInfoHeaderOffset::Size, 40);
		Write(info, NC2Layout::BitmapInfoHeaderOffset::Width, width);
		Write(info, NC2Layout::BitmapInfoHeaderOffset::Height, height);
		Write<std::uint16_t>(info, NC2Layout::BitmapInfoHeaderOffset::Planes, 1);
		Write<std::uint16_t>(info, NC2Layout::BitmapInfoHeaderOffset::BitCount, 24);
		Write(info, NC2Layout::BitmapInfoHeaderOffset::ImageSize, imageBytes);
		std::byte header[14]{ };
		Write<std::uint16_t>(header, NC2Layout::BitmapFileHeaderOffset::Signature, 0x4D42);
		Write(header, NC2Layout::BitmapFileHeaderOffset::FileSize, imageBytes + 54u);
		Write<std::uint32_t>(header, NC2Layout::BitmapFileHeaderOffset::PixelDataOffset, 54);

		void* memory = Runtime_AllocateWithNewHandler(sizeof(CFile));

		if (!memory)
			return;

		mFile = ::new (memory) CFile(filename, false);

		if (!mFile->OpenForWriting(true))
		{
			Close();

			return;
		}

		mFile->Write(header, sizeof(header));
		mFile->Write(info, sizeof(info));
	}

	// Original function: FUN_00498697; repeated closes are explicitly supported.
	void CBitmapFileBMP::Close()
	{
		if (mFile != nullptr)
		{
			mFile->Delete(1);
			mFile = nullptr;
		}
	}
}