#pragma once

#include <cstdint>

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
#ifdef _WIN32
	inline constexpr bool HasHardwareTerrain = true;
#else
	inline constexpr bool HasHardwareTerrain = false;
#endif

	// Remaster-only services; no serialized or original runtime layouts change.
	bool IsHardwareRendererSelected();
	bool SubmitHardwareTerrain(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SScanline* rows, std::uint32_t mode);

	class CTerrainRenderer;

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

	[[nodiscard]] inline auto BeginTerrainPass(NXBasics::CBitmap* bitmap)
	{
		if constexpr (HasHardwareTerrain)
		{
			return CTerrainPass(bitmap);
		}
		else
		{

			return nullptr;
		}
	}
}