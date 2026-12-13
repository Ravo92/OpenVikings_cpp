#include "GouraudShader.h"
#include "XBitmap.h"
#include "XPalette.h"

int main()
{
	NXBasics::CBitmap bitmap(6, 6, 2);
	bitmap.Fill(0x00002040u);
	NXBasics::CPalette palette;
	auto* colour = palette.GetColorData();
	colour[0] = 0x20;
	colour[1] = 0x40;
	colour[2] = 0x80;
	colour[3] = 0;

	// Constant texture coordinates sample a single palette entry across the clipped triangle.
	const std::uint8_t texture = 0, coverage = 128;
	NToolGouraudShader::CGouraudShader shader;
	shader.bitmap = &bitmap;
	shader.texture = &texture;
	shader.alphaTexture = &coverage;
	shader.palette = &palette;
	shader.vertices[0] = { -2, -1, 0, 0, 128 };
	shader.vertices[1] = { 6, -1, 0, 0, 128 };
	shader.vertices[2] = { -2, 7, 0, 0, 128 };
	shader.XShade_Alpha_SSE2();

	if (bitmap.Draw_GetPixel_Long(0, 0) != 0x00403030u || bitmap.Draw_GetPixel_Long(5, 5) != 0x00002040u)
		return 1;

	shader.XShade_SSE2();

	for (int y = 0; y < 6; ++y)
	{
		for (int x = 0; x < 6; ++x)
		{
			if (bitmap.Draw_GetPixel_Long(x, y) != (x + y < 5 ? 0x00804020u : 0x00002040u))
				return 2;
		}
	}

	return 0;
}