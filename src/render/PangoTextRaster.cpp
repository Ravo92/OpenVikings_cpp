#include "TextRaster.h"
#include "XTextEncoding.h"

#include <pango/pangocairo.h>
#include <algorithm>
#include <memory>

namespace NRemaster::Rendering
{
	bool RasterizeText(STextRaster& raster)
	{
		const int size = raster.size, wrap = raster.wrap;
		const auto utf8 = NXBasics::Text_FromWide(raster.text.data(), raster.text.size());
		static thread_local const std::unique_ptr<PangoFontMap, decltype(&g_object_unref)> map(pango_cairo_font_map_new(), g_object_unref);

		if (!map || utf8.empty())
			return false;

		std::unique_ptr<PangoContext, decltype(&g_object_unref)> context(pango_font_map_create_context(map.get()), g_object_unref);
		std::unique_ptr<PangoLayout, decltype(&g_object_unref)> layout(pango_layout_new(context.get()), g_object_unref);
		auto* description = pango_font_description_from_string("Sans");
		pango_font_description_set_absolute_size(description, size * PANGO_SCALE);
		pango_layout_set_font_description(layout.get(), description);
		pango_font_description_free(description);
		pango_layout_set_text(layout.get(), utf8.c_str(), static_cast<int>(utf8.size()));

		if (wrap)
		{
			pango_layout_set_width(layout.get(), wrap * PANGO_SCALE);
			pango_layout_set_wrap(layout.get(), PANGO_WRAP_WORD_CHAR);
		}

		auto* attributes = pango_attr_list_new();
		pango_attr_list_insert(attributes, pango_attr_line_height_new_absolute((size + 2) * PANGO_SCALE));
		pango_layout_set_attributes(layout.get(), attributes);
		pango_attr_list_unref(attributes);

		PangoRectangle ink{ }, logical{ };
		pango_layout_get_pixel_extents(layout.get(), &ink, &logical);
		raster.advance = logical.width;
		raster.lineHeight = logical.height;
		raster.left = std::max(0, -ink.x);
		raster.top = std::max(0, -ink.y);
		raster.width = raster.left + std::max(logical.width, ink.x + ink.width) + 2;
		raster.height = raster.top + std::max(logical.height, ink.y + ink.height) + 2;

		if (!raster.ValidDimensions())
			return false;

		// Pango indexes UTF-8 bytes. The engine's caret table indexes wide characters.
		raster.carets.reserve(raster.text.size() + 1);

		for (auto* p = utf8.c_str();; p = g_utf8_next_char(p))
		{
			PangoRectangle caret{ };
			pango_layout_get_cursor_pos(layout.get(), static_cast<int>(p - utf8.c_str()), &caret, nullptr);
			raster.carets.push_back(static_cast<float>(caret.x) / PANGO_SCALE);

			if (!*p)
				break;
		}

		raster.pixels.resize(static_cast<std::size_t>(raster.width) * raster.height);
		std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(raster.pixels.data()), CAIRO_FORMAT_ARGB32, raster.width, raster.height, raster.width * 4), cairo_surface_destroy);
		std::unique_ptr<cairo_t, decltype(&cairo_destroy)> canvas(cairo_create(surface.get()), cairo_destroy);
		cairo_move_to(canvas.get(), raster.left, raster.top);
		cairo_set_source_rgb(canvas.get(), 1, 1, 1);
		pango_cairo_show_layout(canvas.get(), layout.get());
		cairo_surface_flush(surface.get());

		if (cairo_status(canvas.get()) != CAIRO_STATUS_SUCCESS || cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS)
			return false;

		// Extract coverage even when Fontconfig selected a colour glyph.

		for (auto& pixel : raster.pixels)
		{
			pixel >>= 24;
		}

		return true;
	}
}