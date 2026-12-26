#pragma once

#include "render/SpriteSubmission.h"
#include <memory>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

namespace NRemaster::Rendering
{
	class CBitmapRenderer;
	struct SPresentProfile;

	class CSpriteRenderer
	{
	  public:
		CSpriteRenderer(ID3D11Device* device, ID3D11DeviceContext* context);
		~CSpriteRenderer();
		CSpriteRenderer(const CSpriteRenderer&) = delete;
		CSpriteRenderer& operator=(const CSpriteRenderer&) = delete;
		bool Begin(NXBasics::CBitmap* bitmap, bool resetTiming = true);
		bool Submit(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, NXBasics::CPalette* palette, ESpriteMode mode, std::uint32_t factor, const NXBasics::SColorRGB* effectColour = nullptr);
		bool DrawSprite(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, NXBasics::CPalette* palette, ESpriteMode mode, std::uint32_t factor);
		bool UnicodeText(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& placed, const std::uint32_t* pixels, std::uint32_t colour);
		bool DrawArea(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, const NXBasics::SColorRGB* colour, std::int32_t strength);
		bool Darken(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue);
		CBitmapRenderer& Bitmaps();
		bool SubmitFill(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& rectangle, std::uint32_t color);
		bool SubmitRemap(NXBasics::CBitmap* bitmap, const std::uint32_t* table);
		bool Tracks(const NXBasics::CBitmap* bitmap) const;
		void CpuAccess(const NXBasics::CBitmap* bitmap, const char* reason);
		void ReleaseBitmap(const NXBasics::CBitmap* bitmap);
		bool Copy(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, bool halfSize);
		bool CopyWrapped(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, const NXBasics::SRectangle& window, bool zoomDrawing);
		bool Tile(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y);
		bool QueueTile(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y);
		bool QueueBitmapImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey);
		bool DrawBitmapImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey);
		bool ClearHud(NXBasics::CBitmap* bitmap, unsigned colour);
		ID3D11ShaderResourceView* GetBitmapImage(NXBasics::CBitmap* bitmap, bool allowHud);
		void Flush(const char* reason = "explicit");
		void FinishPass();
		void FinishPresentedFrame(SPresentProfile& profile) noexcept;
		bool DefersHudBatch() const;
		void Invalidate(const void* manager);
		void LogShadeFallback(const void* manager, std::uint32_t id, NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y, NXBasics::CPalette* palette, std::uint32_t factor);
		bool Uses(const NXBasics::CBitmap* bitmap) const;

	  private:
		struct SState;
		std::unique_ptr<SState> mState;
		bool SubmitDarken(NXBasics::CBitmap* bitmap, const NXBasics::SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue);
	};
}