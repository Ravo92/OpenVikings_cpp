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
#include "gTerrainShaderCSBatch.h"
#include "gTerrainShaderCSTriangleBatch.h"
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <functional>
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
			std::uint32_t lights[3]{ };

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
			UINT layer = 0;
			UINT count = 1;
		};

		struct SReplay
		{
			std::vector<SCommand> commands;
			std::vector<SScanline> rows;
		};

		static_assert(sizeof(SConstants) == 160);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11ComputeShader> shader, triangleShader, batchShader, triangleBatchShader;
		ComPtr<ID3D11Buffer> constants;
		ComPtr<ID3D11Buffer> scanlineBuffer;
		ComPtr<ID3D11ShaderResourceView> scanlineView;
		UINT scanlineCapacity = 0;
		ComPtr<ID3D11Buffer> commandBuffer;
		ComPtr<ID3D11ShaderResourceView> commandView;
		UINT commandCapacity = 0;
		std::vector<UINT> tileLayers, order;
		std::vector<SConstants> batchData;
		std::vector<SDispatch> batches;
		bool batching = true;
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
		std::uint64_t triangles = 0, rasterRows = 0, maskedTriangles = 0;
		std::uint64_t scanlineUpdates = 0, scanlineAllocations = 0, immutableScanlines = 0, scanlineBytes = 0;
		std::uint64_t assetHits = 0, assetUploads = 0, assetUploadBytes = 0, assetEvictions = 0;

		struct STerrainTiming
		{
			ComPtr<ID3D11Query> disjoint, start, finish;
			std::uint64_t frame = 0, dispatches = 0, uploads = 0, bytes = 0;
			std::uint64_t commands = 0, batchedCommands = 0, largestBatch = 0;
			NXBasics::SRectangle view{ 0, 0, 0, 0 };
			const char* layer = nullptr;
			bool strip = false;
		};

		const char* passLayer = nullptr;
		std::vector<STerrainTiming> timings;
		bool timingAvailable = true;
		std::size_t pendingTimings = 0;

		void DisableTiming(HRESULT status)
		{
			timingAvailable = false;
			pendingTimings = 0;
			Logging::Event(Logging::ECategory::Renderer, "terrain_timing_unavailable", "revision=46 HRESULT=0x%08X", static_cast<unsigned>(status));
		}

		STerrainTiming* BeginTiming(const NXBasics::SRectangle& view, const std::vector<SDispatch>& submitted, std::uint64_t uploads, std::uint64_t bytes)
		{
			const auto frame = CurrentProfileFrame();

			if (!frame || !timingAvailable)
				return nullptr;

			auto sample = std::find_if(timings.begin(), timings.end(), [](const STerrainTiming& timing)
			                           {

				                           return !timing.frame;
			                           });

			if (sample == timings.end())
			{
				try
				{
					timings.emplace_back();
				}
				catch (const std::bad_alloc&)
				{
					DisableTiming(E_OUTOFMEMORY);

					return nullptr;
				}

				sample = timings.end() - 1;
				D3D11_QUERY_DESC query{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
				auto result = device->CreateQuery(&query, &sample->disjoint);
				query.Query = D3D11_QUERY_TIMESTAMP;

				if (SUCCEEDED(result))
					result = device->CreateQuery(&query, &sample->start);

				if (SUCCEEDED(result))
					result = device->CreateQuery(&query, &sample->finish);

				if (FAILED(result))
				{
					DisableTiming(result);

					return nullptr;
				}
			}

			sample->frame = frame;
			sample->layer = passLayer;
			sample->view = view;
			sample->strip = IsNarrowPass(view);
			sample->commands = commands.size();
			sample->dispatches = submitted.size();
			sample->batchedCommands = 0;
			sample->largestBatch = 0;

			if (submitted.size() == commands.size())
			{
				sample->largestBatch = 1;
			}
			else
			{
				for (const auto& dispatch : submitted)
				{
					if (dispatch.count > 1)
						sample->batchedCommands += dispatch.count;

					sample->largestBatch = (std::max<std::uint64_t>)(sample->largestBatch, dispatch.count);
				}
			}

			sample->uploads = uploads;
			sample->bytes = bytes;
			++pendingTimings;
			context->Begin(sample->disjoint.Get());
			context->End(sample->start.Get());

			return &*sample;
		}

		void PollTimings()
		{
			if (!pendingTimings)
				return;

			for (auto& sample : timings)
			{
				if (!sample.frame)
					continue;

				D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{ };
				UINT64 start = 0, finish = 0;
				auto result = context->GetData(sample.disjoint.Get(), &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_OK)
					result = context->GetData(sample.start.Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_OK)
					result = context->GetData(sample.finish.Get(), &finish, sizeof(finish), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_FALSE)
					continue;

				if (FAILED(result))
				{
					DisableTiming(result);

					return;
				}

				const bool valid = !clock.Disjoint && clock.Frequency && finish >= start;
				const double milliseconds = valid ? 1000.0 * static_cast<double>(finish - start) / static_cast<double>(clock.Frequency) : -1.0;
				Logging::Event(Logging::ECategory::Renderer, "terrain_gpu_profile", "revision=46 frame=%llu observed_frame=%llu bitmap_x=%d bitmap_y=%d width=%d height=%d narrow=%u commands=%llu dispatches=%llu batched_commands=%llu largest_batch=%llu asset_uploads=%llu asset_bytes=%llu gpu_ms=%.5f layer=%s", sample.frame, CurrentProfileFrame(), sample.view.x, sample.view.y, sample.view.width, sample.view.height, static_cast<unsigned>(sample.strip), sample.commands, sample.dispatches, sample.batchedCommands, sample.largestBatch, sample.uploads, sample.bytes, milliseconds, sample.layer);
				sample.frame = 0;
				--pendingTimings;
			}
		}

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

			if (batching)
			{
				auto result = device->CreateComputeShader(gTerrainShaderCSBatch, sizeof(gTerrainShaderCSBatch), nullptr, &batchShader);

				if (SUCCEEDED(result))
					result = device->CreateComputeShader(gTerrainShaderCSTriangleBatch, sizeof(gTerrainShaderCSTriangleBatch), nullptr, &triangleBatchShader);

				if (FAILED(result))
				{
					batching = false;
					Logging::Event(Logging::ECategory::Renderer, "terrain_batch_unavailable", "revision=46 HRESULT=0x%08X; using individual GPU dispatches", static_cast<unsigned>(result));
				}
			}

			Logging::Event(Logging::ECategory::Renderer, "terrain_hardware_ready", "revision=46 feature_level=0x%X gpu_rows=%u reuse_inputs=%u batching=%u", static_cast<unsigned>(device->GetFeatureLevel()), static_cast<unsigned>(gpuRows), static_cast<unsigned>(reuseInputs), static_cast<unsigned>(batching));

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

			if (reuseInputs)
			{
				if (scanlineCapacity < bytes && !scanlineGrowthFailed)
				{
					constexpr UINT stride = sizeof(SScanline);
					UINT elements = 64;

					while (elements < bytes / stride)
					{
						elements *= 2;
					}

					const auto capacity = (std::min)(elements, bitmaps->BufferElements(stride)) * stride;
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
						Logging::Event(Logging::ECategory::Renderer, "terrain_scanline_reuse_unavailable", "revision=46 requested_bytes=%u; using immutable inputs for larger passes", capacity);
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

					if (!cachedInputs.empty() && bytes > bitmaps->AvailableCacheBytes() && cachedInputs.find(source) == cachedInputs.end())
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

		static constexpr UINT SchedulingTile = 8;

		static bool IsNarrowPass(const NXBasics::SRectangle& view)
		{
			// At most two tiles on one axis. The revision 44 menu strips saved
			// less than five percent of dispatches with sorting and staging.
			constexpr int extent = 2 * static_cast<int>(SchedulingTile);

			return view.width <= extent || view.height <= extent;
		}

		// All writes, including alpha reads, stay inside the submitted half-open bounds.
		// Each touched tile advances to a later layer. Only disjoint commands may share
		// a layer, so regrouping by material cannot reorder writes to the same pixel.
		bool PrepareBatches(std::vector<SDispatch>& dispatches)
		{
			constexpr UINT stride = sizeof(SConstants);
			const UINT limit = bitmaps->BufferElements(stride);

			constexpr UINT tile = SchedulingTile;

			if (!batching || IsNarrowPass(bitmap->GetRectangle()) || dispatches.size() < 2 || dispatches.size() > limit)
				return false;

			const UINT columns = (bitmap->GetRectangle().width + tile - 1) / tile;
			const UINT lines = (bitmap->GetRectangle().height + tile - 1) / tile;
			tileLayers.assign(columns * lines, 0);
			order.resize(dispatches.size());

			for (UINT i = 0; i < dispatches.size(); ++i)
			{
				const auto& bounds = commands[i].dirty;

				if (bounds.x < 0 || bounds.y < 0 || bounds.width <= 0 || bounds.height <= 0 || bounds.width > bitmap->GetRectangle().width - bounds.x || bounds.height > bitmap->GetRectangle().height - bounds.y)
					return false;

				const UINT left = bounds.x / tile, right = (bounds.x + bounds.width + tile - 1) / tile;
				const UINT top = bounds.y / tile, bottom = (bounds.y + bounds.height + tile - 1) / tile;
				UINT layer = 0;

				for (UINT y = top; y < bottom; ++y)
				{
					const auto* row = tileLayers.data() + y * columns;
					layer = (std::max)(layer, *std::max_element(row + left, row + right));
				}

				for (UINT y = top; y < bottom; ++y)
				{
					auto* row = tileLayers.data() + y * columns;
					std::fill(row + left, row + right, layer + 1);
				}

				order[i] = i;
				dispatches[i].layer = layer;
			}

			const auto earlier = [&](UINT a, UINT b)
			{
				const auto& left = dispatches[a];
				const auto& right = dispatches[b];

				if (left.layer != right.layer)
					return left.layer < right.layer;

				if (left.kernel != right.kernel)
					return std::less<ID3D11ComputeShader*>{ }(left.kernel, right.kernel);

				return std::lexicographical_compare(left.inputs + 1, left.inputs + 4, right.inputs + 1, right.inputs + 4, std::less<ID3D11ShaderResourceView*>{ });
			};
			std::sort(order.begin(), order.end(), earlier);
			batches.clear();
			batchData.clear();

			for (const UINT index : order)
			{
				const auto& draw = dispatches[index];

				if (batches.empty() || batches.back().count == D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION || batches.back().layer != draw.layer || batches.back().kernel != draw.kernel || !std::equal(draw.inputs, draw.inputs + 4, batches.back().inputs))
				{
					batches.push_back(draw);
					continue;
				}

				auto& batch = batches.back();

				if (batch.count == 1)
				{
					batchData.push_back(batch.constants);
					// Only the batched kernel interprets b0.x as a command offset.
					batch.constants.baseRow = static_cast<UINT>(batchData.size() - 1);
				}

				batchData.push_back(draw.constants);
				++batch.count;
				batch.groupsX = (std::max)(batch.groupsX, draw.groupsX);
				batch.constants.rowCount = (std::max)(batch.constants.rowCount, draw.constants.rowCount);
			}

			if (batchData.empty())
				return false;

			if (commandCapacity < batchData.size())
			{
				const UINT capacity = (std::min)(limit, (std::max)(static_cast<UINT>(batchData.size()), commandCapacity * 2));
				auto view = MakeInput(nullptr, capacity * stride, DXGI_FORMAT_UNKNOWN, stride, &commandBuffer);

				if (!view)
					return false;

				commandView = std::move(view);
				commandCapacity = capacity;
			}

			const D3D11_BOX area{ 0, 0, 0, static_cast<UINT>(batchData.size()) * stride, 1, 1 };
			context->UpdateSubresource(commandBuffer.Get(), 0, &area, batchData.data(), 0, 0);

			return true;
		}

		bool Render()
		{
			SBitmapTarget target;

			if (!Initialize() || !bitmaps->Prepare(bitmap, target))
				return false;

			if (rows.size() > bitmaps->BufferElements(sizeof(SScanline)))
				return false;

			CFramePhaseScope inputProfile(EFramePhase::TerrainInputs);
			const auto uploadsBefore = assetUploads;
			const auto bytesBefore = assetUploadBytes;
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

					if (command.lights[0])
					{
						const bool minimumLight = (command.mode & 4) && (data.vertices[0].brightness || data.vertices[1].brightness || data.vertices[2].brightness);

						for (unsigned vertex = 0; vertex < 3; ++vertex)
						{
							data.vertices[vertex].brightness = static_cast<int>(command.lights[vertex] | (minimumLight ? 0x800u : 0u));
						}

						++maskedTriangles;
					}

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

			bool grouped = false;

			try
			{
				grouped = PrepareBatches(dispatches);
			}
			catch (const std::bad_alloc&)
			{
				// Optional scheduling storage. The original GPU commands remain intact.
			}

			const auto& submitted = grouped ? batches : dispatches;
			inputProfile.End();

			if (!bitmaps->Commit(target, dirty, std::move(software), info))
				return false;

			CFramePhaseScope submitProfile(EFramePhase::TerrainSubmit);
			// Limit the disjoint interval to terrain submission. Sprite queries
			// and journal checkpoints must stay outside this interval.
			auto* timing = BeginTiming(target.view, submitted, assetUploads - uploadsBefore, assetUploadBytes - bytesBefore);
			ID3D11ShaderResourceView* empty = nullptr;
			context->PSSetShaderResources(0, 1, &empty);
			ID3D11ComputeShader* active = nullptr;
			ID3D11ShaderResourceView* const* boundInputs = nullptr;
			ID3D11UnorderedAccessView* output = target.output;
			ID3D11Buffer* constantBuffer = constants.Get();
			context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
			context->CSSetConstantBuffers(0, 1, &constantBuffer);

			if (grouped)
				context->CSSetShaderResources(4, 1, commandView.GetAddressOf());

			for (const auto& dispatch : submitted)
			{
				auto* kernel = dispatch.kernel;

				if (dispatch.count > 1)
					kernel = kernel == triangleShader.Get() ? triangleBatchShader.Get() : batchShader.Get();

				if (active != kernel)
				{
					active = kernel;
					context->CSSetShader(active, nullptr, 0);
				}

				context->UpdateSubresource(constants.Get(), 0, nullptr, &dispatch.constants, 0, 0);

				if (boundInputs == nullptr || !std::equal(dispatch.inputs, dispatch.inputs + 4, boundInputs))
				{
					boundInputs = dispatch.inputs;
					context->CSSetShaderResources(0, 4, boundInputs);
				}

				context->Dispatch(dispatch.groupsX, dispatch.constants.rowCount, dispatch.count);
			}

			if (timing)
			{
				context->End(timing->finish.Get());
				context->End(timing->disjoint.Get());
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
			ID3D11ShaderResourceView* empty[5]{ };
			ID3D11UnorderedAccessView* noOutput = nullptr;
			ID3D11Buffer* noConstants = nullptr;
			context->CSSetShaderResources(0, 5, empty);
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
		mState->batching = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_single_dispatch") == 0;
		mState->gpuRows = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_cpu_rows") == 0;
		mState->reuseInputs = properties == nullptr || properties->Property_GetIntegerValue("gfx_terrain_immutable_inputs") == 0;
	}

	CTerrainRenderer::~CTerrainRenderer() = default;

	bool CTerrainRenderer::IsUsable() const
	{

		return !mState->disabled && mState->device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0;
	}

	bool CTerrainRenderer::Begin(NXBasics::CBitmap* bitmap, CBitmapRenderer& bitmaps, const char* layer)
	{
		const auto& rectangle = bitmap->GetRectangle();

		if (!IsUsable() || !bitmaps.IsUsable() || rectangle.x != 0 || rectangle.y != 0 || rectangle.width <= 0 || rectangle.height <= 0 || rectangle.width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || rectangle.height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || bitmap->GetDepth() != 2 || bitmap->GetBytesPerPixel() != 4 || bitmap->GetStorageAddress() == nullptr)
			return false;

		// If the optional kernel is unavailable, submit CPU rows to the original GPU pixel path.

		if (mState->gpuRows && mState->triangleShader == nullptr)
		{
			const auto result = mState->device->CreateComputeShader(gTerrainShaderCSTriangle, sizeof(gTerrainShaderCSTriangle), nullptr, &mState->triangleShader);

			if (FAILED(result))
			{
				mState->gpuRows = false;
				Logging::Event(Logging::ECategory::Renderer, "terrain_gpu_rows_unavailable", "revision=46 HRESULT=0x%08X", static_cast<unsigned>(result));
			}
		}

		mState->passLayer = layer;
		mState->bitmap = bitmap;
		mState->bitmaps = &bitmaps;
		bitmaps.BeginPass();
		mState->rows.clear();
		mState->commands.clear();

		return true;
	}

	bool CTerrainRenderer::Submit(const CGouraudShader& shader, const SScanline* rows, std::uint32_t mode, bool middleOnLeft, const std::uint32_t* lights)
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

			if (lights)
				std::copy_n(lights, 3, command.lights);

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

	void CTerrainRenderer::PollTimings()
	{
		mState->PollTimings();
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
				Logging::Event(Logging::ECategory::Renderer, "terrain_input_summary", "revision=46 reuse_inputs=%u scanline_updates=%llu scanline_allocations=%llu immutable_scanlines=%llu scanline_bytes=%llu scanline_capacity_bytes=%u asset_hits=%llu asset_uploads=%llu asset_upload_bytes=%llu asset_evictions=%llu retained_inputs=%zu gpu_triangles=%llu gpu_rows=%llu masked_triangles=%llu", static_cast<unsigned>(mState->reuseInputs), static_cast<unsigned long long>(mState->scanlineUpdates), static_cast<unsigned long long>(mState->scanlineAllocations), static_cast<unsigned long long>(mState->immutableScanlines), static_cast<unsigned long long>(mState->scanlineBytes), mState->scanlineCapacity, static_cast<unsigned long long>(mState->assetHits), static_cast<unsigned long long>(mState->assetUploads), static_cast<unsigned long long>(mState->assetUploadBytes), static_cast<unsigned long long>(mState->assetEvictions), mState->cachedInputs.size(), static_cast<unsigned long long>(mState->triangles), static_cast<unsigned long long>(mState->rasterRows), static_cast<unsigned long long>(mState->maskedTriangles));
				mState->triangles = mState->rasterRows = mState->maskedTriangles = 0;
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

		if (const auto* mask = STerrainLightMask::current;
		    mask && mask->vertices[0])
		{
			const std::uint32_t lights[]{ mask->vertices[&a - shader.vertices], mask->vertices[&b - shader.vertices], mask->vertices[&c - shader.vertices] };

			return gActiveTerrain->Submit(sorted, nullptr, mode, middleOnLeft, lights);
		}

		return gActiveTerrain->Submit(sorted, nullptr, mode, middleOnLeft);
	}

	bool SubmitHardwareTerrain(const CGouraudShader& shader, const SScanline* rows, std::uint32_t mode)
	{

		return gActiveTerrain != nullptr && gActiveTerrain->Submit(shader, rows, mode);
	}

	CTerrainPass::CTerrainPass(NXBasics::CBitmap* bitmap, const char* layer)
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

		if (mRenderer != nullptr && mRenderer->Begin(bitmap, sprites->Bitmaps(), layer))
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