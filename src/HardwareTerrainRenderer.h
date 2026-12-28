#pragma once

#include "render/TerrainSubmission.h"
#include <memory>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace NRemaster::Rendering
{
	class CBitmapRenderer;

	class CTerrainRenderer
	{
	  public:
		CTerrainRenderer(ID3D11Device* device, ID3D11DeviceContext* context);
		~CTerrainRenderer();
		CTerrainRenderer(const CTerrainRenderer&) = delete;
		CTerrainRenderer& operator=(const CTerrainRenderer&) = delete;
		bool IsUsable() const;
		bool Begin(NXBasics::CBitmap* bitmap, CBitmapRenderer& bitmaps, const char* layer);
		bool Submit(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SScanline* rows, std::uint32_t mode, bool middleOnLeft = false, const std::uint32_t* lights = nullptr);
		void End();
		void PollTimings();

	  private:
		struct SState;
		std::unique_ptr<SState> mState;
	};
}