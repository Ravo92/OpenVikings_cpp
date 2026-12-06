#pragma once

#include <cstdint>
#include <memory>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace NXBasics
{
	class CBitmap;
}

namespace NToolGouraudShader
{
	class CGouraudShader;
	struct SScanline;
}

namespace NRemaster::Rendering
{
	class CBitmapRenderer;
	// Remaster-only services; no serialized or original runtime layouts change.
	bool IsHardwareRendererSelected();
	bool SubmitHardwareTerrain(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SScanline* rows, std::uint32_t mode);

	class CTerrainRenderer
	{
	  public:
		CTerrainRenderer(ID3D11Device* device, ID3D11DeviceContext* context);
		~CTerrainRenderer();
		CTerrainRenderer(const CTerrainRenderer&) = delete;
		CTerrainRenderer& operator=(const CTerrainRenderer&) = delete;
		bool Begin(NXBasics::CBitmap* bitmap, CBitmapRenderer& bitmaps);
		bool Submit(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SScanline* rows, std::uint32_t mode);
		void End();

	  private:
		struct SState;
		std::unique_ptr<SState> mState;
	};

	class CTerrainPass
	{
	  public:
		explicit CTerrainPass(NXBasics::CBitmap* bitmap);
		~CTerrainPass();
		CTerrainPass(const CTerrainPass&) = delete;
		CTerrainPass& operator=(const CTerrainPass&) = delete;

	  private:
		CTerrainRenderer* mRenderer = nullptr;
	};
}