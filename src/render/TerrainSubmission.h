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
	struct SVertex;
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
	bool SubmitHardwareTriangle(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SVertex& a, const NToolGouraudShader::SVertex& b, const NToolGouraudShader::SVertex& c, bool middleOnLeft, std::uint32_t mode);
	bool SubmitHardwareTerrain(const NToolGouraudShader::CGouraudShader& shader, const NToolGouraudShader::SScanline* rows, std::uint32_t mode);

	// The original Gouraud shader keeps its CPU brightness for replay. Only
	// the GPU triangle submission reads these unmodified per-corner inputs.
	struct STerrainLightMask
	{
		std::uint32_t vertices[3];
		inline static thread_local const STerrainLightMask* current = nullptr;

		STerrainLightMask(std::uint32_t a, std::uint32_t b, std::uint32_t c) : vertices{ a, b, c }
		{
			current = this;
		}

		~STerrainLightMask()
		{
			current = nullptr;
		}
	};

	class CTerrainRenderer;

	class CTerrainPass
	{
	  public:
		explicit CTerrainPass(NXBasics::CBitmap* bitmap, const char* layer);
		~CTerrainPass();
		CTerrainPass(const CTerrainPass&) = delete;
		CTerrainPass& operator=(const CTerrainPass&) = delete;

	  private:
		CTerrainRenderer* mRenderer = nullptr;
	};

	[[nodiscard]] inline auto BeginTerrainPass(NXBasics::CBitmap* bitmap, const char* layer = "original")
	{
		if constexpr (HasHardwareTerrain)
		{
			return CTerrainPass(bitmap, layer);
		}
		else
		{

			return nullptr;
		}
	}
}