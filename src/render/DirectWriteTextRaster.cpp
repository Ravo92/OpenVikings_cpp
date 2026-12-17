#include "TextRaster.h"

#include <Windows.h>
#include <dwrite_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace NRemaster::Rendering
{
	using Microsoft::WRL::ComPtr;

	namespace
	{
		class BitmapTextRenderer final : public IDWriteTextRenderer
		{
		  public:
			IDWriteBitmapRenderTarget* target;
			IDWriteRenderingParams* parameters;

			BitmapTextRenderer(IDWriteBitmapRenderTarget* bitmap, IDWriteRenderingParams* rendering) : target(bitmap), parameters(rendering)
			{
			}

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** result) override
			{
				if (result == nullptr)
					return E_POINTER;

				*result = nullptr;

				if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer))
				{
					*result = static_cast<IDWriteTextRenderer*>(this);
					AddRef();
					return S_OK;
				}

				return E_NOINTERFACE;
			}

			ULONG STDMETHODCALLTYPE AddRef() override
			{

				return 1;
			}

			ULONG STDMETHODCALLTYPE Release() override
			{

				return 1;
			}

			HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override
			{
				*disabled = FALSE;

				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* matrix) override
			{
				*matrix = { 1, 0, 0, 1, 0, 0 };

				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* scale) override
			{
				*scale = 1;

				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override
			{

				return target->DrawGlyphRun(x, y, mode, run, parameters, RGB(255, 255, 255), nullptr);
			}

			HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override
			{

				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override
			{

				return S_OK;
			}

			HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override
			{

				return E_NOTIMPL;
			}
		};

		struct DirectWriteRuntime
		{
			ComPtr<IDWriteFactory> factory;
			ComPtr<IDWriteGdiInterop> interop;
			ComPtr<IDWriteRenderingParams> parameters;

			DirectWriteRuntime()
			{
				if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(factory.GetAddressOf()))))
				{

					return;
				}

				factory->GetGdiInterop(&interop);
				factory->CreateCustomRenderingParams(1.0f, 0.0f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_NATURAL, &parameters);
			}
		};
	}

	bool RasterizeText(STextRaster& raster)
	{
		static DirectWriteRuntime runtime;

		if (!runtime.factory || !runtime.interop || !runtime.parameters)
			return false;

		const auto& wide = raster.text;
		const int size = raster.size, wrap = raster.wrap;
		ComPtr<IDWriteTextFormat> format;

		if (FAILED(runtime.factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(size), L"", &format)))
			return false;

		format->SetWordWrapping(wrap > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
		format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, static_cast<float>(size + 2), static_cast<float>(size));
		// The first strong character determines paragraph direction.

		for (wchar_t character : wide)
		{
			WORD type = 0;
			GetStringTypeW(CT_CTYPE2, &character, 1, &type);

			if (type == C2_RIGHTTOLEFT)
			{
				format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
				format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
				break;
			}

			if (type == C2_LEFTTORIGHT)
				break;
		}

		ComPtr<IDWriteTextLayout> layout;

		if (FAILED(runtime.factory->CreateTextLayout(wide.data(), static_cast<UINT32>(wide.size()), format.Get(), static_cast<float>(wrap > 0 ? wrap : 32768), 65536.0f, &layout)))
			return false;

		DWRITE_TEXT_METRICS metrics{ };
		DWRITE_OVERHANG_METRICS overhang{ };

		if (FAILED(layout->GetMetrics(&metrics)) || FAILED(layout->GetOverhangMetrics(&overhang)))
			return false;

		// Use the measured width for an unwrapped right-to-left paragraph.

		if (wrap == 0)
		{
			layout->SetMaxWidth((std::max)(1.0f, metrics.widthIncludingTrailingWhitespace));
			layout->GetMetrics(&metrics);
		}

		raster.advance = static_cast<int>(std::ceil(metrics.widthIncludingTrailingWhitespace));
		raster.lineHeight = static_cast<int>(std::ceil(metrics.height));
		raster.carets.resize(raster.text.size() + 1);

		for (UINT32 position = 0; position <= raster.text.size(); ++position)
		{
			FLOAT caretX = 0, caretY = 0;
			DWRITE_HIT_TEST_METRICS hit{ };

			if (SUCCEEDED(layout->HitTestTextPosition(position, FALSE, &caretX, &caretY, &hit)))
				raster.carets[position] = caretX;
		}

		const int left = static_cast<int>(std::ceil((std::max)(0.0f, overhang.left)));
		const int top = static_cast<int>(std::ceil((std::max)(0.0f, overhang.top)));
		raster.left = left;
		raster.top = top;
		raster.width = raster.advance + left + static_cast<int>(std::ceil((std::max)(0.0f, overhang.right))) + 2;
		raster.height = raster.lineHeight + top + static_cast<int>(std::ceil((std::max)(0.0f, overhang.bottom))) + 2;

		if (!raster.ValidDimensions())
			return false;

		ComPtr<IDWriteBitmapRenderTarget> target;

		if (FAILED(runtime.interop->CreateBitmapRenderTarget(nullptr, raster.width, raster.height, &target)))
			return false;

		target->SetPixelsPerDip(1);
		ComPtr<IDWriteBitmapRenderTarget1> grayscale;

		if (SUCCEEDED(target.As(&grayscale)))
			grayscale->SetTextAntialiasMode(DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE);

		const HDC dc = target->GetMemoryDC();
		PatBlt(dc, 0, 0, raster.width, raster.height, BLACKNESS);
		BitmapTextRenderer renderer(target.Get(), runtime.parameters.Get());

		if (FAILED(layout->Draw(nullptr, &renderer, static_cast<float>(left), static_cast<float>(top))))
			return false;

		GdiFlush();
		DIBSECTION dib{ };

		if (GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(dib), &dib) == 0 || dib.dsBm.bmBits == nullptr || dib.dsBm.bmBitsPixel != 32)
			return false;

		raster.pixels.resize(static_cast<std::size_t>(raster.width) * raster.height);
		// GetMemoryDC returns a top-down DIB regardless of the reported height sign.

		for (int row = 0; row < raster.height; ++row)
		{
			std::memcpy(raster.pixels.data() + static_cast<std::size_t>(row) * raster.width, static_cast<const std::byte*>(dib.dsBm.bmBits) + static_cast<std::size_t>(row) * dib.dsBm.bmWidthBytes, static_cast<std::size_t>(raster.width) * 4);
		}

		return true;
	}
}