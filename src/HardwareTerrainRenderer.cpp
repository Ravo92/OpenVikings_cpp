#include "HardwareBitmapRenderer.h"
#include "HardwareSpriteRenderer.h"
#include "HardwareTerrainRenderer.h"
#include "C2EngineTerrainData.h"
#include "C2LifetimeAccess.h"
#include "C2LifetimeGlobals.h"
#include "GouraudShader.h"
#include "MasterPropertyManager.h"
#include "RemasterLog.h"
#include "RendererFrameProfile.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBitmap.h"
#include "XPalette.h"
#include "XPixelFormatConverter.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <unordered_map>
#include <vector>

namespace NRemaster::Rendering
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using namespace NToolGouraudShader;
		CTerrainRenderer* gActiveTerrain = nullptr;
		constexpr UINT MaximumScanlineBufferBytes = 32u * 1024u * 1024u;
		constexpr std::size_t MaximumCachedInputs = 128;

		// Integer pixel arithmetic deliberately follows Shade in GouraudShader.cpp.
		// Scan conversion, clipping and triangle order remain on the original path.
		constexpr char TerrainShader[] = R"(
struct Row { int x; int width; int2 attributes[6]; };
StructuredBuffer<Row> rows : register(t0);
Buffer<uint> texels : register(t1);
Buffer<uint> coverage : register(t2);
Buffer<uint> palette : register(t3);
RWTexture2D<uint> output : register(u0);
cbuffer Command : register(b0) {
    uint baseRow, rowCount, firstY, mode;
    uint4 masks;
    uint4 shifts;
    int4 origin;
};
int advance(int value, int delta, uint pixel) { return asint(asuint(value) + asuint(delta) * pixel); }
uint shadeChannel(uint color, int light, int delta, uint pixel) {
    int packed = clamp(advance((light << 16) >> 16, (delta << 16) >> 16, pixel), -32768, 32767);
    return min((((color >> 4) * asuint(packed)) & 65535u) >> 7, 255u);
}
[numthreads(64, 1, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    if (id.y >= rowCount) return;
    Row row = rows[baseRow + id.y];
    if (id.x >= (uint)max(row.width, 0)) return;
    bool vertexColor = (mode & 1) != 0, alpha = (mode & 2) != 0, simd = (mode & 4) != 0;
    int u = advance(row.attributes[0].x, row.attributes[0].y, id.x);
    int v = advance(row.attributes[1].x, row.attributes[1].y, id.x);
    uint offset = simd ? (asuint(u) >> 16) | ((asuint(v) >> 16) << 8) : asuint((v >> 8) & ~255) + asuint(u >> 16);
    uint color = palette[texels[offset]];
    uint2 position = uint2(row.x + id.x, firstY + id.y) + uint2(origin.xy);
    uint old = alpha ? output[position] : 0;
    uint a = alpha ? coverage[offset] : 0;
    uint result = 0;
    int light = advance(row.attributes[2].x >> 7, row.attributes[2].y >> 7, id.x);
    for (uint i = 0; i < (simd ? 4u : 3u); ++i) {
        uint c = (color >> (i * 8)) & 255;
        uint channel;
        if (simd) {
            channel = shadeChannel(c, row.attributes[2].x >> 12, row.attributes[2].y >> 12, id.x);
            if (alpha) channel = min(channel * a + ((old >> (i * 8)) & 255) * (256 - a), 65535u) >> 8;
            result |= channel << (i * 8);
        } else {
            uint product = c * asuint(light);
            channel = product >> 16;
            if (vertexColor) {
                int vertex = advance(row.attributes[5 - i].x >> 8, row.attributes[5 - i].y >> 8, id.x);
                channel = min((channel * asuint(vertex)) >> 15, 255u);
                if (alpha) channel = ((((old & masks[i]) >> (shifts[i] & 31)) * (255 - a)) + channel * a) >> 8;
                result |= channel << (shifts[i] & 31);
            } else if (alpha) {
                uint packed = asuint(light) > 65536 ? (channel > 255 ? masks[i] : channel << (shifts[i] & 31)) : product >> ((16 - shifts[i]) & 31);
                uint blended = ((old & masks[i]) * (255 - a) + packed * a) >> 8;
                if (i != 0) blended &= masks[i];
                result += blended;
            } else if (asuint(light) > 65536) {
                result |= channel > 255 ? masks[i] : channel << (shifts[i] & 31);
            } else {
                result |= channel << (shifts[i] & 31);
            }
        }
    }
    output[position] = result;
}
)";

		bool Check(HRESULT result, const char* operation)
		{
			if (SUCCEEDED(result))
				return true;

			Logging::Event(Logging::ECategory::Renderer, "terrain_hardware_failed", "operation=%s HRESULT=0x%08X; using software", operation, static_cast<unsigned>(result));

			return false;
		}
	}

	struct CTerrainRenderer::SState
	{
		struct SCommand
		{
			CGouraudShader shader;
			std::uint32_t baseRow, mode, maxWidth;
			NXBasics::SRectangle dirty;
		};

		struct SInput
		{
			const void* source;
			const void* snapshot;
			ComPtr<ID3D11ShaderResourceView> view;
		};

		struct SCachedInput
		{
			std::vector<std::uint8_t> bytes;
			ComPtr<ID3D11ShaderResourceView> view;
			DXGI_FORMAT format;
			UINT stride;
			std::uint64_t lastUse;
		};

		struct SConstants
		{
			std::uint32_t baseRow, rowCount, firstY, mode;
			std::uint32_t masks[4], shifts[4];
			std::int32_t origin[4];
		};

		struct SDispatch
		{
			SConstants constants;
			ID3D11ShaderResourceView* inputs[4];
			UINT groupsX;
		};

		struct SReplay
		{
			std::vector<SCommand> commands;
			std::vector<SScanline> rows;
			std::vector<std::vector<std::uint8_t>> textures;
			std::vector<std::unique_ptr<NXBasics::CPalette>> palettes;
		};

		static_assert(sizeof(SConstants) == 64);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11ComputeShader> shader;
		ComPtr<ID3D11Buffer> constants;
		ComPtr<ID3D11Buffer> scanlineBuffer;
		ComPtr<ID3D11ShaderResourceView> scanlineView;
		UINT scanlineCapacity = 0;
		std::unordered_map<const void*, SCachedInput> cachedInputs;
		std::uint64_t inputUse = 0;
		CBitmapRenderer* bitmaps = nullptr;
		std::vector<SCommand> commands;
		std::vector<SScanline> rows;
		NXBasics::CBitmap* bitmap = nullptr;
		bool disabled = false;
		bool reuseInputs = true, scanlineGrowthFailed = false;
		ULONGLONG summaryStart = 0, renderMilliseconds = 0;
		std::uint64_t completedPasses = 0, completedCommands = 0;
		std::uint64_t scanlineUpdates = 0, scanlineAllocations = 0, immutableScanlines = 0, scanlineBytes = 0;
		std::uint64_t assetHits = 0, assetUploads = 0, assetUploadBytes = 0, assetEvictions = 0;

		bool Initialize()
		{
			if (shader != nullptr)
				return true;

			ComPtr<ID3DBlob> code, errors;

			if (!Check(D3DCompile(TerrainShader, sizeof(TerrainShader) - 1, "HardwareTerrainRenderer", nullptr, nullptr, "CS", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors), "compile"))
			{
				if (errors != nullptr)
					Logging::Event(Logging::ECategory::Renderer, "terrain_shader_error", "%s", static_cast<const char*>(errors->GetBufferPointer()));

				return false;
			}

			D3D11_BUFFER_DESC buffer{ };
			buffer.ByteWidth = sizeof(SConstants);
			buffer.Usage = D3D11_USAGE_DEFAULT;
			buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (!Check(device->CreateBuffer(&buffer, nullptr, &constants), "constants"))
				return false;

			if (!Check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), "shader"))
				return false;

			Logging::Event(Logging::ECategory::Renderer, "terrain_hardware_ready", "revision=36 feature_level=0x%X reuse_inputs=%u", static_cast<unsigned>(device->GetFeatureLevel()), static_cast<unsigned>(reuseInputs));

			return true;
		}

		ComPtr<ID3D11ShaderResourceView> MakeInput(const void* data, UINT bytes, DXGI_FORMAT format, UINT stride, ComPtr<ID3D11Buffer>* retained = nullptr)
		{
			D3D11_BUFFER_DESC buffer{ };
			buffer.ByteWidth = bytes;
			buffer.Usage = retained == nullptr ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
			buffer.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			buffer.StructureByteStride = format == DXGI_FORMAT_UNKNOWN ? stride : 0;
			buffer.MiscFlags = format == DXGI_FORMAT_UNKNOWN ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
			const D3D11_SUBRESOURCE_DATA initial{ data, 0, 0 };
			ComPtr<ID3D11Buffer> resource;
			ComPtr<ID3D11ShaderResourceView> view;

			const auto allocated = device->CreateBuffer(&buffer, data != nullptr ? &initial : nullptr, &resource);

			if (FAILED(allocated))
			{
				if (retained == nullptr)
					Check(allocated, "input_buffer");

				return view;
			}

			D3D11_SHADER_RESOURCE_VIEW_DESC description{ };
			description.Format = format;
			description.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			description.Buffer.NumElements = bytes / stride;
			const auto bound = device->CreateShaderResourceView(resource.Get(), &description, &view);

			if (FAILED(bound))
			{
				if (retained == nullptr)
					Check(bound, "input_view");

				return { };
			}

			if (retained != nullptr)
				*retained = std::move(resource);

			return view;
		}

		ComPtr<ID3D11ShaderResourceView> MakeScanlineInput(UINT bytes)
		{
			scanlineBytes += bytes;

			if (reuseInputs && bytes <= MaximumScanlineBufferBytes)
			{
				if (scanlineCapacity < bytes && !scanlineGrowthFailed)
				{
					constexpr UINT stride = sizeof(SScanline);
					UINT elements = 64;

					while (elements < bytes / stride)
					{
						elements *= 2;
					}

					const auto capacity = (std::min)(elements, MaximumScanlineBufferBytes / stride) * stride;
					auto view = MakeInput(nullptr, capacity, DXGI_FORMAT_UNKNOWN, stride, &scanlineBuffer);

					if (view != nullptr)
					{
						scanlineView = std::move(view);
						scanlineCapacity = capacity;
						++scanlineAllocations;
					}
					else
					{
						scanlineGrowthFailed = true;
						Logging::Event(Logging::ECategory::Renderer, "terrain_scanline_reuse_unavailable", "revision=36 requested_bytes=%u; using immutable inputs for larger passes", capacity);
					}
				}

				if (scanlineCapacity >= bytes)
				{
					// Update the valid prefix after any earlier draws using the same resource.
					const D3D11_BOX area{ 0, 0, 0, bytes, 1, 1 };
					context->UpdateSubresource(scanlineBuffer.Get(), 0, &area, rows.data(), 0, 0);
					++scanlineUpdates;

					return scanlineView;
				}
			}

			++immutableScanlines;

			return MakeInput(rows.data(), bytes, DXGI_FORMAT_UNKNOWN, sizeof(SScanline));
		}

		ComPtr<ID3D11ShaderResourceView> MakeAssetInput(const void* source, const void* data, UINT bytes, DXGI_FORMAT format, UINT stride)
		{
			if (reuseInputs)
			{
				auto found = cachedInputs.find(source);

				// An address can survive a palette update or be recycled for a new texture.

				if (found != cachedInputs.end() && found->second.format == format && found->second.stride == stride && found->second.bytes.size() == bytes && std::memcmp(found->second.bytes.data(), data, bytes) == 0)
				{
					found->second.lastUse = ++inputUse;
					++assetHits;

					return found->second.view;
				}
			}

			auto view = MakeInput(data, bytes, format, stride);

			if (view == nullptr)
				return view;

			++assetUploads;
			assetUploadBytes += bytes;

			if (reuseInputs)
			{
				try
				{
					const auto* first = static_cast<const std::uint8_t*>(data);
					SCachedInput input{ std::vector<std::uint8_t>(first, first + bytes), view, format, stride, ++inputUse };

					if (cachedInputs.size() >= MaximumCachedInputs && cachedInputs.find(source) == cachedInputs.end())
					{
						const auto oldest = std::min_element(cachedInputs.begin(), cachedInputs.end(), [](const auto& a, const auto& b)
						                                     {

							                                     return a.second.lastUse < b.second.lastUse;
						                                     });
						cachedInputs.erase(oldest);
						++assetEvictions;
					}

					cachedInputs.insert_or_assign(source, std::move(input));
				}
				catch (const std::bad_alloc&)
				{
					// The current pass owns its uploaded view even when retention fails.
				}
			}

			return view;
		}

		bool IsTexture(const void* source)
		{
			if (NC2E2::gE2StaticDataTexturesManager == nullptr)
				return false;

			NXBasics::CListBase::Iterator iterator(*static_cast<NXBasics::CListBase*>(NC2E2::gE2StaticDataTexturesManager));

			for (auto* entry = static_cast<NC2E2::SE2StaticDataTextureData*>(iterator.First()); entry != nullptr; entry = static_cast<NC2E2::SE2StaticDataTextureData*>(iterator.Next()))
			{
				const auto* image = entry->bitmap;

				if (image != nullptr && image->GetUnclippedPixelPtr(0, 0) == source && image->GetRectangle().width == 256 && image->GetRectangle().height == 256 && NC2Lifetime::Read<std::uint32_t>(image, NXBasics::BitmapOffset::RowByteCount) == 256)
					return true;
			}

			return false;
		}

		bool Render()
		{
			SBitmapTarget target;

			if (!Initialize() || !bitmaps->Prepare(bitmap, target))
				return false;

			if (rows.size() > (std::numeric_limits<UINT>::max)() / sizeof(SScanline))
				return false;

			CFramePhaseScope inputProfile(EFramePhase::TerrainInputs);
			auto scanlines = MakeScanlineInput(static_cast<UINT>(rows.size() * sizeof(SScanline)));

			if (scanlines == nullptr)
				return false;

			// Keep replay inputs alive after the terrain pass and across asset destruction.
			auto replay = std::make_shared<SReplay>();
			replay->commands = commands;
			replay->rows = rows;
			std::vector<SInput> textures, palettes;
			const auto missing = (std::numeric_limits<std::size_t>::max)();
			const auto input = [&](std::vector<SInput>& inputs, const void* source, const NXBasics::CPalette* palette) -> std::size_t
			{
				for (std::size_t i = 0; i < inputs.size(); ++i)
				{
					if (inputs[i].source == source)
						return i;
				}

				const void* snapshot;
				const void* upload;

				if (palette != nullptr)
				{
					auto& copy = replay->palettes.emplace_back(std::make_unique<NXBasics::CPalette>(*palette));
					snapshot = copy.get();
					upload = copy->GetColorData();
				}
				else
				{
					if (!IsTexture(source))
						return missing;

					const auto* pixels = static_cast<const std::uint8_t*>(source);
					snapshot = replay->textures.emplace_back(pixels, pixels + 65536).data();
					upload = snapshot;
				}

				auto view = MakeAssetInput(source, upload, palette != nullptr ? 1024 : 65536, palette != nullptr ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R8_UINT, palette != nullptr ? 4 : 1);

				if (view == nullptr)
					return missing;

				inputs.push_back({ source, snapshot, std::move(view) });

				return inputs.size() - 1;
			};

			std::vector<SDispatch> dispatches;
			dispatches.reserve(commands.size());
			auto dirty = commands.front().dirty;

			for (auto& command : replay->commands)
			{
				const auto texture = input(textures, command.shader.texture, nullptr);
				const bool alpha = (command.mode & 2) != 0;
				const auto coverage = alpha ? input(textures, command.shader.alphaTexture, nullptr) : missing;
				const auto palette = input(palettes, command.shader.palette->GetColorData(), command.shader.palette);

				if (texture == missing || palette == missing || (alpha && coverage == missing))
					return false;

				command.shader.texture = static_cast<const std::uint8_t*>(textures[texture].snapshot);
				command.shader.alphaTexture = alpha ? static_cast<const std::uint8_t*>(textures[coverage].snapshot) : nullptr;
				command.shader.palette = const_cast<NXBasics::CPalette*>(static_cast<const NXBasics::CPalette*>(palettes[palette].snapshot));

				SConstants data{ command.baseRow, static_cast<UINT>(command.shader.height), static_cast<UINT>(command.shader.firstY), command.mode, { }, { }, { target.view.x, target.view.y, 0, 0 } };

				for (UINT i = 0; i < 3; ++i)
				{
					const UINT channel = 2 - i;
					data.masks[i] = NC2Lifetime::Read<UINT>(NXBasics::g32BitPixelConverter, NC2Layout::TrueColorConverterOffset::RedMask + channel * 4);
					data.shifts[i] = i == 0 ? 0 : NC2Lifetime::Read<UINT>(NXBasics::g32BitPixelConverter, NC2Layout::TrueColorConverterOffset::RedLeftShift + channel * 4);
				}

				dispatches.push_back({ data, { scanlines.Get(), textures[texture].view.Get(), alpha ? textures[coverage].view.Get() : nullptr, palettes[palette].view.Get() }, (command.maxWidth + 63) / 64 });
				dirty.CombineWith(command.dirty);
			}

			SReplayInfo info;
			info.commands = info.terrain = commands.size();
			info.extraBytes = rows.size() * sizeof(SScanline) + commands.size() * sizeof(SCommand) + textures.size() * 65536u + palettes.size() * sizeof(NXBasics::CPalette);
			auto software = [root = target.root, view = target.view, replay]()
			{
				NXBasics::CBitmap alias(root, view);

				for (const auto& command : replay->commands)
				{
					auto shader = command.shader;
					shader.bitmap = &alias;
					ShadeSoftwarePrepared(shader, replay->rows.data() + command.baseRow, command.mode);
				}
			};

			inputProfile.End();

			if (!bitmaps->Commit(target, dirty, std::move(software), info))
				return false;

			CFramePhaseScope submitProfile(EFramePhase::TerrainSubmit);
			ID3D11ShaderResourceView* empty = nullptr;
			context->PSSetShaderResources(0, 1, &empty);
			context->CSSetShader(shader.Get(), nullptr, 0);
			ID3D11UnorderedAccessView* output = target.output;
			ID3D11Buffer* constantBuffer = constants.Get();
			context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
			context->CSSetConstantBuffers(0, 1, &constantBuffer);

			for (const auto& dispatch : dispatches)
			{
				context->UpdateSubresource(constants.Get(), 0, nullptr, &dispatch.constants, 0, 0);
				context->CSSetShaderResources(0, 4, dispatch.inputs);
				context->Dispatch(dispatch.groupsX, dispatch.constants.rowCount, 1);
			}

			Unbind();
			submitProfile.End();
			bitmaps->CheckpointIfFull();

			return true;
		}

		void Unbind()
		{
			ID3D11ShaderResourceView* empty[4]{ };
			ID3D11UnorderedAccessView* noOutput = nullptr;
			ID3D11Buffer* noConstants = nullptr;
			context->CSSetShaderResources(0, 4, empty);
			context->CSSetUnorderedAccessViews(0, 1, &noOutput, nullptr);
			context->CSSetConstantBuffers(0, 1, &noConstants);
			context->CSSetShader(nullptr, nullptr, 0);
		}

		void ReplaySoftware()
		{
			for (auto& command : commands)
			{
				ShadeSoftwarePrepared(command.shader, rows.data() + command.baseRow, command.mode);
			}
		}
	};

	bool IsHardwareRendererSelected()
	{
		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		return properties == nullptr || !properties->Property_DoesExists("gfx_renderer") || properties->Property_GetIntegerValue("gfx_renderer") != 0;
	}

	CTerrainRenderer::CTerrainRenderer(ID3D11Device* device, ID3D11DeviceContext* context) : mState(std::make_unique<SState>())
	{
		mState->device = device;
		mState->context = context;
		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
		mState->reuseInputs = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_immutable_inputs") == 0;
	}

	CTerrainRenderer::~CTerrainRenderer() = default;

	bool CTerrainRenderer::Begin(NXBasics::CBitmap* bitmap, CBitmapRenderer& bitmaps)
	{
		const auto& rectangle = bitmap->GetRectangle();

		if (mState->disabled || !bitmaps.IsUsable() || mState->device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || rectangle.x != 0 || rectangle.y != 0 || rectangle.width <= 0 || rectangle.height <= 0 || rectangle.width > 16384 || rectangle.height > 16384 || NC2Lifetime::Read<UINT>(bitmap, NXBasics::BitmapOffset::BytesPerPixel) != 4 || NC2Lifetime::Read<const void*>(bitmap, NXBasics::BitmapOffset::TrueColorMemory) == nullptr)
			return false;

		mState->bitmap = bitmap;
		mState->bitmaps = &bitmaps;
		bitmaps.BeginPass();
		mState->rows.clear();
		mState->commands.clear();

		return true;
	}

	bool CTerrainRenderer::Submit(const CGouraudShader& shader, const SScanline* rows, std::uint32_t mode)
	{
		if (shader.height <= shader.skipRows)
			return true;

		if (shader.bitmap != mState->bitmap || shader.skipRows < 0 || shader.height > 1400 || shader.firstY + shader.skipRows < 0 || shader.firstY + shader.height > shader.bitmap->GetRectangle().height)
		{
			End();
			gActiveTerrain = nullptr;
			return false;
		}

		UINT maxWidth = 0;
		int left = shader.bitmap->GetRectangle().width, right = 0;

		for (int index = shader.skipRows; index < shader.height; ++index)
		{
			const auto& row = rows[index];

			if (row.width <= 0)
				continue;

			bool valid = row.x >= 0 && row.width <= shader.bitmap->GetRectangle().width - row.x;
			maxWidth = (std::max)(maxWidth, static_cast<UINT>(row.width));

			for (int channel = 0; channel < 2; ++channel)
			{
				const auto& attribute = row.attributes[channel];
				const auto last = static_cast<std::int64_t>(attribute.value) + static_cast<std::int64_t>(attribute.delta) * (row.width - 1);
				valid = valid && attribute.value >= 0 && attribute.value <= 0xFFFFFF && last >= 0 && last <= 0xFFFFFF;
			}

			if (!valid)
			{
				End();
				gActiveTerrain = nullptr;
				return false;
			}

			left = (std::min)(left, row.x);
			right = (std::max)(right, row.x + row.width);
		}

		if (maxWidth == 0)
			return true;

		try
		{
			SState::SCommand command{ shader, static_cast<UINT>(mState->rows.size()), mode, maxWidth, { left, shader.firstY + shader.skipRows, right - left, shader.height - shader.skipRows } };
			command.shader.firstY += shader.skipRows;
			command.shader.height -= shader.skipRows;
			command.shader.skipRows = 0;
			mState->rows.insert(mState->rows.end(), rows + shader.skipRows, rows + shader.height);
			mState->commands.push_back(command);
		}
		catch (const std::bad_alloc&)
		{
			End();
			gActiveTerrain = nullptr;
			return false;
		}

		return true;
	}

	void CTerrainRenderer::End()
	{
		if (mState->commands.empty())
		{

			return;
		}

		bool success = false;
		const auto started = GetTickCount64();

		try
		{
			CSoftwareScope scope;
			success = mState->Render();
		}
		catch (const std::bad_alloc&)
		{
			mState->Unbind();
		}

		if (!success)
		{
			FlushHardwareSprites(mState->bitmap, "terrain_cpu_fallback");
			mState->ReplaySoftware();
			mState->disabled = true;
			Logging::Event(Logging::ECategory::Renderer, "terrain_software_fallback", "commands=%zu; hardware terrain disabled for this device", mState->commands.size());
		}
		else if (Logging::Enabled(Logging::ECategory::Renderer))
		{
			const auto finished = GetTickCount64();

			if (mState->summaryStart == 0)
				mState->summaryStart = started;

			++mState->completedPasses;
			mState->completedCommands += mState->commands.size();
			mState->renderMilliseconds += finished - started;

			if (finished - mState->summaryStart >= 5000)
			{
				Logging::Event(Logging::ECategory::Renderer, "terrain_hardware_summary", "passes=%llu commands=%llu submit_ms=%llu elapsed_ms=%llu", static_cast<unsigned long long>(mState->completedPasses), static_cast<unsigned long long>(mState->completedCommands), static_cast<unsigned long long>(mState->renderMilliseconds), static_cast<unsigned long long>(finished - mState->summaryStart));
				Logging::Event(Logging::ECategory::Renderer, "terrain_input_summary", "revision=36 reuse_inputs=%u scanline_updates=%llu scanline_allocations=%llu immutable_scanlines=%llu scanline_bytes=%llu scanline_capacity_bytes=%u asset_hits=%llu asset_uploads=%llu asset_upload_bytes=%llu asset_evictions=%llu retained_inputs=%zu", static_cast<unsigned>(mState->reuseInputs), static_cast<unsigned long long>(mState->scanlineUpdates), static_cast<unsigned long long>(mState->scanlineAllocations), static_cast<unsigned long long>(mState->immutableScanlines), static_cast<unsigned long long>(mState->scanlineBytes), mState->scanlineCapacity, static_cast<unsigned long long>(mState->assetHits), static_cast<unsigned long long>(mState->assetUploads), static_cast<unsigned long long>(mState->assetUploadBytes), static_cast<unsigned long long>(mState->assetEvictions), mState->cachedInputs.size());
				mState->scanlineUpdates = mState->scanlineAllocations = mState->immutableScanlines = mState->scanlineBytes = 0;
				mState->assetHits = mState->assetUploads = mState->assetUploadBytes = mState->assetEvictions = 0;
				mState->summaryStart = finished;
				mState->completedPasses = mState->completedCommands = mState->renderMilliseconds = 0;
			}
		}

		mState->commands.clear();
		mState->rows.clear();
	}

	bool SubmitHardwareTerrain(const CGouraudShader& shader, const SScanline* rows, std::uint32_t mode)
	{

		return gActiveTerrain != nullptr && gActiveTerrain->Submit(shader, rows, mode);
	}

	CTerrainPass::CTerrainPass(NXBasics::CBitmap* bitmap)
	{
		if (gActiveTerrain != nullptr || !IsHardwareRendererSelected())
			return;

		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		if (display == nullptr)
		{

			return;
		}

		auto* sprites = display->GetSpriteRenderer();

		if (sprites == nullptr)
		{

			return;
		}

		sprites->Flush("terrain_order");
		mRenderer = display->GetTerrainRenderer();

		if (mRenderer != nullptr && mRenderer->Begin(bitmap, sprites->Bitmaps()))
		{
			gActiveTerrain = mRenderer;
		}
		else
		{
			mRenderer = nullptr;
		}
	}

	CTerrainPass::~CTerrainPass()
	{
		if (mRenderer != nullptr)
		{
			gActiveTerrain = nullptr;
			mRenderer->End();
		}
	}
}