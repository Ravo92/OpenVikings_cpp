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
#include "gTerrainShaderCS.h"
#include "gTerrainShaderCSTriangle.h"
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
			bool triangle, middleOnLeft;

			void Replay(NXBasics::CBitmap* destination, const std::vector<SScanline>& rows) const
			{
				auto copy = shader;
				copy.bitmap = destination;

				if (triangle)
				{
					// Recovery can run while the caller still owns the original scanline table.
					static thread_local SScanline scratch[1400];
					copy.SetupAndSubmit(mode, scratch);
					ShadeSoftwarePrepared(copy, scratch, mode);
				}
				else
				{
					ShadeSoftwarePrepared(copy, rows.data() + baseRow, mode);
				}
			}
		};

		struct SInput
		{
			const void* source;
			const void* snapshot;
			ComPtr<ID3D11ShaderResourceView> view;
		};

		struct SCachedInput
		{
			SReplayAsset asset;
			const void* pixels;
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
			SVertex vertices[3];
		};

		struct SDispatch
		{
			SConstants constants;
			ID3D11ShaderResourceView* inputs[4];
			UINT groupsX;
			ID3D11ComputeShader* kernel;
		};

		struct SReplay
		{
			std::vector<SCommand> commands;
			std::vector<SScanline> rows;
		};

		static_assert(sizeof(SConstants) == 160);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11ComputeShader> shader, triangleShader;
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
		bool gpuRows = true, reuseInputs = true, scanlineGrowthFailed = false;
		ULONGLONG summaryStart = 0, renderMilliseconds = 0;
		std::uint64_t completedPasses = 0, completedCommands = 0;
		std::uint64_t triangles = 0, rasterRows = 0;
		std::uint64_t scanlineUpdates = 0, scanlineAllocations = 0, immutableScanlines = 0, scanlineBytes = 0;
		std::uint64_t assetHits = 0, assetUploads = 0, assetUploadBytes = 0, assetEvictions = 0;

		bool Initialize()
		{
			if (shader != nullptr)
				return true;

			D3D11_BUFFER_DESC buffer{ };
			buffer.ByteWidth = sizeof(SConstants);
			buffer.Usage = D3D11_USAGE_DEFAULT;
			buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (!Check(device->CreateBuffer(&buffer, nullptr, &constants), "constants"))
				return false;

			if (!Check(device->CreateComputeShader(gTerrainShaderCS, sizeof(gTerrainShaderCS), nullptr, &shader), "shader"))
				return false;

			Logging::Event(Logging::ECategory::Renderer, "terrain_hardware_ready", "revision=38 feature_level=0x%X gpu_rows=%u reuse_inputs=%u", static_cast<unsigned>(device->GetFeatureLevel()), static_cast<unsigned>(gpuRows), static_cast<unsigned>(reuseInputs));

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
						Logging::Event(Logging::ECategory::Renderer, "terrain_scanline_reuse_unavailable", "revision=38 requested_bytes=%u; using immutable inputs for larger passes", capacity);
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

		ComPtr<ID3D11ShaderResourceView> MakeAssetInput(const void* source, const NXBasics::CPalette* palette, SReplayAsset& asset)
		{
			const UINT bytes = palette != nullptr ? 1024u : 65536u;
			const UINT stride = palette != nullptr ? 4u : 1u;
			const auto format = palette != nullptr ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R8_UINT;

			if (reuseInputs)
			{
				auto found = cachedInputs.find(source);

				// An address can survive a palette update or be recycled for a new texture.

				if (found != cachedInputs.end() && found->second.format == format && found->second.stride == stride && std::memcmp(found->second.pixels, source, bytes) == 0)
				{
					found->second.lastUse = ++inputUse;
					++assetHits;
					asset = found->second.asset;

					return found->second.view;
				}
			}

			// Share one immutable snapshot between the cache and every pending replay.
			// A replacement or LRU eviction only releases the cache's reference.
			const void* data;

			if (palette != nullptr)
			{
				auto copy = std::make_shared<NXBasics::CPalette>(*palette);
				data = copy->GetColorData();
				asset = { std::move(copy), sizeof(NXBasics::CPalette) };
			}
			else
			{
				const auto* first = static_cast<const std::uint8_t*>(source);
				auto copy = std::make_shared<std::vector<std::uint8_t>>(first, first + bytes);
				data = copy->data();
				asset = { std::shared_ptr<const void>(copy, data), bytes };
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
					SCachedInput input{ asset, data, view, format, stride, ++inputUse };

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

				if (image != nullptr && image->GetStorageAddress() == source && image->GetRectangle().width == 256 && image->GetRectangle().height == 256 && image->GetRowByteCount() == 256)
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
			ComPtr<ID3D11ShaderResourceView> scanlines;

			if (!rows.empty())
				scanlines = MakeScanlineInput(static_cast<UINT>(rows.size() * sizeof(SScanline)));

			if (!rows.empty() && scanlines == nullptr)
				return false;

			// Keep replay inputs alive after the terrain pass and across asset destruction.
			auto replay = std::make_shared<SReplay>();
			replay->commands = commands;
			replay->rows = rows;
			SReplayInfo info;
			std::vector<SInput> textures, palettes;
			const auto missing = (std::numeric_limits<std::size_t>::max)();
			const auto input = [&](std::vector<SInput>& inputs, const void* source, const NXBasics::CPalette* palette) -> std::size_t
			{
				for (std::size_t i = 0; i < inputs.size(); ++i)
				{
					if (inputs[i].source == source)
						return i;
				}

				if (palette == nullptr && !IsTexture(source))
					return missing;

				SReplayAsset asset;
				auto view = MakeAssetInput(source, palette, asset);

				if (view == nullptr)
					return missing;

				inputs.push_back({ source, asset.owner.get(), std::move(view) });
				info.assets.push_back(std::move(asset));

				return inputs.size() - 1;
			};

			std::vector<SDispatch> dispatches;
			dispatches.reserve(commands.size());
			auto dirty = commands.front().dirty;
			std::uint64_t triangleCount = 0, rowCount = 0;

			SConstants common{ };

			for (UINT i = 0; i < 3; ++i)
			{
				const UINT channel = 2 - i;
				common.masks[i] = NC2Lifetime::Read<UINT>(NXBasics::g32BitPixelConverter, NC2Layout::TrueColorConverterOffset::RedMask + channel * 4);
				common.shifts[i] = i == 0 ? 0 : NC2Lifetime::Read<UINT>(NXBasics::g32BitPixelConverter, NC2Layout::TrueColorConverterOffset::RedLeftShift + channel * 4);
			}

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

				auto data = common;
				data.baseRow = command.baseRow;
				data.rowCount = static_cast<UINT>(command.shader.height);
				data.firstY = static_cast<UINT>(command.shader.firstY);
				data.mode = command.mode;
				data.origin[0] = target.view.x;
				data.origin[1] = target.view.y;
				data.origin[2] = command.shader.clipRight;
				data.origin[3] = command.middleOnLeft ? 1 : 0;

				if (command.triangle)
				{
					if (triangleShader == nullptr)
						return false;

					std::memcpy(data.vertices, command.shader.vertices, sizeof(data.vertices));
					++triangleCount;
					rowCount += data.rowCount;
				}

				dispatches.push_back({ data, { scanlines.Get(), textures[texture].view.Get(), alpha ? textures[coverage].view.Get() : nullptr, palettes[palette].view.Get() }, (command.maxWidth + 63) / 64, command.triangle ? triangleShader.Get() : shader.Get() });
				dirty.CombineWith(command.dirty);
			}

			info.commands = info.terrain = commands.size();
			info.extraBytes = rows.size() * sizeof(SScanline) + commands.size() * sizeof(SCommand);
			auto software = [root = target.root, view = target.view, replay]()
			{
				NXBasics::CBitmap alias(root, view);

				for (const auto& command : replay->commands)
				{
					command.Replay(&alias, replay->rows);
				}
			};

			inputProfile.End();

			if (!bitmaps->Commit(target, dirty, std::move(software), info))
				return false;

			CFramePhaseScope submitProfile(EFramePhase::TerrainSubmit);
			ID3D11ShaderResourceView* empty = nullptr;
			context->PSSetShaderResources(0, 1, &empty);
			ID3D11ComputeShader* active = nullptr;
			ID3D11ShaderResourceView* const* boundInputs = nullptr;
			ID3D11UnorderedAccessView* output = target.output;
			ID3D11Buffer* constantBuffer = constants.Get();
			context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
			context->CSSetConstantBuffers(0, 1, &constantBuffer);

			for (const auto& dispatch : dispatches)
			{
				if (active != dispatch.kernel)
				{
					active = dispatch.kernel;
					context->CSSetShader(active, nullptr, 0);
				}

				context->UpdateSubresource(constants.Get(), 0, nullptr, &dispatch.constants, 0, 0);

				if (boundInputs == nullptr || !std::equal(dispatch.inputs, dispatch.inputs + 4, boundInputs))
				{
					boundInputs = dispatch.inputs;
					context->CSSetShaderResources(0, 4, boundInputs);
				}

				context->Dispatch(dispatch.groupsX, dispatch.constants.rowCount, 1);
			}

			triangles += triangleCount;
			rasterRows += rowCount;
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
				command.Replay(command.shader.bitmap, rows);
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
		mState->gpuRows = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_cpu_rows") == 0;
		mState->reuseInputs = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_immutable_inputs") == 0;
	}

	CTerrainRenderer::~CTerrainRenderer() = default;

	bool CTerrainRenderer::Begin(NXBasics::CBitmap* bitmap, CBitmapRenderer& bitmaps)
	{
		const auto& rectangle = bitmap->GetRectangle();

		if (mState->disabled || !bitmaps.IsUsable() || mState->device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || rectangle.x != 0 || rectangle.y != 0 || rectangle.width <= 0 || rectangle.height <= 0 || rectangle.width > 16384 || rectangle.height > 16384 || bitmap->GetDepth() != 2 || bitmap->GetBytesPerPixel() != 4 || bitmap->GetStorageAddress() == nullptr)
			return false;

		// If the optional kernel is unavailable, submit CPU rows to the original GPU pixel path.

		if (mState->gpuRows && mState->triangleShader == nullptr)
		{
			const auto result = mState->device->CreateComputeShader(gTerrainShaderCSTriangle, sizeof(gTerrainShaderCSTriangle), nullptr, &mState->triangleShader);

			if (FAILED(result))
			{
				mState->gpuRows = false;
				Logging::Event(Logging::ECategory::Renderer, "terrain_gpu_rows_unavailable", "revision=38 HRESULT=0x%08X", static_cast<unsigned>(result));
			}
		}

		mState->bitmap = bitmap;
		mState->bitmaps = &bitmaps;
		bitmaps.BeginPass();
		mState->rows.clear();
		mState->commands.clear();

		return true;
	}

	bool CTerrainRenderer::Submit(const CGouraudShader& shader, const SScanline* rows, std::uint32_t mode, bool middleOnLeft)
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

		if (rows == nullptr)
		{
			if (!mState->gpuRows)
				return false;

			// Only skip per-row validation when both edge and span interpolation
			// stay inside the 16.16 domain and the complete 256x256 texture.
			int low = shader.vertices[0].x, high = low;

			for (const auto& vertex : shader.vertices)
			{
				if (vertex.x < -32768 || vertex.x > 32767 || vertex.y < -32768 || vertex.y > 32767 || static_cast<UINT>(vertex.u) > 255 || static_cast<UINT>(vertex.v) > 255)
					return false;

				low = (std::min)(low, vertex.x);
				high = (std::max)(high, vertex.x);
			}

			if (high - low > 32767)
				return false;

			left = (std::max)(0, low);
			right = (std::min)(shader.clipRight, high);
			maxWidth = static_cast<UINT>((std::max)(0, right - left));
		}

		for (int index = shader.skipRows; rows != nullptr && index < shader.height; ++index)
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
			SState::SCommand command{ shader, static_cast<UINT>(mState->rows.size()), mode, maxWidth, { left, shader.firstY + shader.skipRows, right - left, shader.height - shader.skipRows }, rows == nullptr, middleOnLeft };
			command.shader.firstY += shader.skipRows;
			command.shader.height -= shader.skipRows;
			command.shader.skipRows = 0;

			if (rows != nullptr)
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
				Logging::Event(Logging::ECategory::Renderer, "terrain_input_summary", "revision=38 reuse_inputs=%u scanline_updates=%llu scanline_allocations=%llu immutable_scanlines=%llu scanline_bytes=%llu scanline_capacity_bytes=%u asset_hits=%llu asset_uploads=%llu asset_upload_bytes=%llu asset_evictions=%llu retained_inputs=%zu gpu_triangles=%llu gpu_rows=%llu", static_cast<unsigned>(mState->reuseInputs), static_cast<unsigned long long>(mState->scanlineUpdates), static_cast<unsigned long long>(mState->scanlineAllocations), static_cast<unsigned long long>(mState->immutableScanlines), static_cast<unsigned long long>(mState->scanlineBytes), mState->scanlineCapacity, static_cast<unsigned long long>(mState->assetHits), static_cast<unsigned long long>(mState->assetUploads), static_cast<unsigned long long>(mState->assetUploadBytes), static_cast<unsigned long long>(mState->assetEvictions), mState->cachedInputs.size(), static_cast<unsigned long long>(mState->triangles), static_cast<unsigned long long>(mState->rasterRows));
				mState->triangles = mState->rasterRows = 0;
				mState->scanlineUpdates = mState->scanlineAllocations = mState->immutableScanlines = mState->scanlineBytes = 0;
				mState->assetHits = mState->assetUploads = mState->assetUploadBytes = mState->assetEvictions = 0;
				mState->summaryStart = finished;
				mState->completedPasses = mState->completedCommands = mState->renderMilliseconds = 0;
			}
		}

		mState->commands.clear();
		mState->rows.clear();
	}

	bool SubmitHardwareTriangle(const CGouraudShader& shader, const SVertex& a, const SVertex& b, const SVertex& c, bool middleOnLeft, std::uint32_t mode)
	{
		if (gActiveTerrain == nullptr || shader.bitmap->GetBytesPerPixel() != 4)
			return false;

		auto sorted = shader;
		sorted.vertices[0] = a;
		sorted.vertices[1] = b;
		sorted.vertices[2] = c;

		return gActiveTerrain->Submit(sorted, nullptr, mode, middleOnLeft);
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