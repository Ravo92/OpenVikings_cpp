#pragma once

#include <cstdint>

namespace NXBasics
{
	class CBitmap;
	class CPalette;
	struct SRectangle;
	struct SColorRGB;
}

namespace NRemaster::Rendering
{
	// Software-only builds draw directly into the bitmap and never queue work.
#ifdef _WIN32
	inline constexpr bool HasHardwareSprites = true;
#else
	inline constexpr bool HasHardwareSprites = false;
#endif

	enum class ESpriteMode : std::uint32_t
	{
		Normal,
		DoubleByteNormal,
		Shade,
		Alpha,
		ShadedAlpha,
		Shadow,
		Transparency,
		SolidFill,
		EffectMatrix,
		PaletteRemap,
		DrawArea,
		Darken,
		ColouredGlyph,
		UnicodeText,
		TimeMask,
		ShadowTimeMask,
		BitmapTile,
		BitmapImage,
		BitmapComposite
	};

	enum class EBitmapImageMode
	{
		Copy,
		MinimapCopy,
		Composite,
		ColourKeyed
	};

	bool SubmitHardwareSprite(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, NXBasics::CPalette* palette, ESpriteMode mode, std::uint32_t factor = 128);
	bool SubmitHardwareColouredGlyph(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, const NXBasics::SColorRGB* colour);
	bool SubmitHardwareUnicodeText(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& placed, const std::uint32_t* pixels, const NXBasics::SColorRGB& colour);
	bool SubmitHardwareDrawArea(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, const NXBasics::SColorRGB* colour, std::int32_t strength);
	bool SubmitHardwareDarken(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue);
	bool SubmitHardwareFill(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& rectangle, std::uint32_t color);
	bool SubmitHardwareRemap(NXBasics::CBitmap* bitmap, const std::uint32_t* table);
	bool TryCopyHardwareBitmap(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, bool halfSize = false);
	bool TryCopyHardwareWrappedBitmap(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, const NXBasics::SRectangle& window, bool zoomDrawing);
	bool TryTileHardwareBitmap(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y);
	bool TryDrawHardwareBitmapImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey = 0);
	bool TryClearHardwareHud(NXBasics::CBitmap* bitmap, unsigned colour);
	void ReleaseHardwareBitmap(const NXBasics::CBitmap* bitmap);
	void FlushHardwareSprites(const NXBasics::CBitmap* bitmap = nullptr, const char* reason = "cpu_access");
	void InvalidateHardwareSprites(const void* manager);

	inline void PrepareCpuAccess(const NXBasics::CBitmap* bitmap, const char* reason)
	{
		if constexpr (HasHardwareSprites)
			FlushHardwareSprites(bitmap, reason);
	}

	// A rejected submission hands the destination back to the CPU. Resolve earlier
	// draws first so the software sprite sees the same background in submission order.
	[[nodiscard]] inline bool TrySubmitSprite(const char* caller, const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, NXBasics::CPalette* palette, ESpriteMode mode, std::uint32_t factor = 128)
	{
		if constexpr (HasHardwareSprites)
		{
			if (SubmitHardwareSprite(manager, id, bitmap, x, y, palette, mode, factor))
				return true;

			FlushHardwareSprites(bitmap, caller);
		}

		return false;
	}

	class CSpriteRenderer;

	class CSpritePass
	{
	  public:
		explicit CSpritePass(NXBasics::CBitmap* bitmap, bool resetTiming = true, bool onlyResident = false);
		~CSpritePass();
		CSpritePass(const CSpritePass&) = delete;
		CSpritePass& operator=(const CSpritePass&) = delete;

	  private:
		CSpriteRenderer* mRenderer = nullptr;
	};

	[[nodiscard]] inline auto BeginSpritePass(NXBasics::CBitmap* bitmap, bool resetTiming, bool onlyResident = false)
	{
		if constexpr (HasHardwareSprites)
		{
			return CSpritePass(bitmap, resetTiming, onlyResident);
		}
		else
		{

			return nullptr;
		}
	}

	class CHardwareGuiFrame
	{
	  public:
		explicit CHardwareGuiFrame(NXBasics::CBitmap* bitmap);
		~CHardwareGuiFrame();
		CHardwareGuiFrame(const CHardwareGuiFrame&) = delete;
		CHardwareGuiFrame& operator=(const CHardwareGuiFrame&) = delete;

	  private:
		bool mOwnsFrame = false;
	};

	[[nodiscard]] inline auto BeginGuiFrame(NXBasics::CBitmap* bitmap)
	{
		if constexpr (HasHardwareSprites)
		{
			return CHardwareGuiFrame(bitmap);
		}
		else
		{

			return nullptr;
		}
	}
}