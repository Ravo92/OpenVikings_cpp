#include "X2DDisplay.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "XMMouseManager.h"
#include "XPixelFormatConverter.h"
#include "RemasterLog.h"
#include "RendererFrameProfile.h"
#include "HardwareTerrainRenderer.h"
#include "HardwareSpriteRenderer.h"
#include "MasterPropertyManager.h"

#include <d3d11.h>
#include "gPresentationShaderVS.h"
#include "gPresentationShaderPS.h"
#include "gPresentationShaderHudPS.h"
#include "gPackedPresentationShaderPS.h"
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <new>

namespace
{
	template <class T>
	void Release(T*& object)
	{
		if (object != nullptr)
			object->Release();

		object = nullptr;
	}

	bool CheckGraphics(HRESULT result)
	{
		if (SUCCEEDED(result))
			return true;

		char message[100];
		wsprintfA(message, "OpenVikings: presentation failed (HRESULT 0x%08X).\n", static_cast<unsigned>(result));
		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "graphics_error", "HRESULT=0x%08X", static_cast<unsigned>(result));
		OutputDebugStringA(message);

		return false;
	}

}

namespace NXSys2DApp
{
	struct CDisplay::SGraphics
	{
		struct SPackedSurface
		{
			ID3D11Texture2D* texture = nullptr;
			ID3D11RenderTargetView* target = nullptr;
			ID3D11ShaderResourceView* image = nullptr;
			UINT width = 0, height = 0;

			void Reset()
			{
				Release(image);
				Release(target);
				Release(texture);
			}
		};

		struct SRenderInfo
		{
			using Clock = std::chrono::steady_clock;
			static constexpr int Width = 376, Height = 124, Margin = 10;

			HDC dc = nullptr;
			HBITMAP bitmap = nullptr;
			HFONT font = nullptr;
			std::uint32_t* pixels = nullptr;
			ID3D11Texture2D* texture = nullptr;
			ID3D11ShaderResourceView* image = nullptr;
			bool attempted = false, ready = false;
			Clock::time_point previousFrame, sampleStart;
			unsigned frames = 0;
			double lastMilliseconds = 0, peakMilliseconds = 0;

			~SRenderInfo()
			{
				Release(image);
				Release(texture);

				if (dc != nullptr)
					DeleteDC(dc);

				if (font != nullptr)
					DeleteObject(font);

				if (bitmap != nullptr)
					DeleteObject(bitmap);
			}

			bool Initialize(ID3D11Device* device)
			{
				if (attempted)
					return ready;

				attempted = true;
				dc = CreateCompatibleDC(nullptr);

				if (dc == nullptr)
					return false;

				BITMAPINFO info{ };
				info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
				info.bmiHeader.biWidth = Width;
				info.bmiHeader.biHeight = -Height;
				info.bmiHeader.biPlanes = 1;
				info.bmiHeader.biBitCount = 32;
				info.bmiHeader.biCompression = BI_RGB;
				void* bits = nullptr;
				bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
				font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

				if (bitmap == nullptr || bits == nullptr || font == nullptr)
					return false;

				const auto previousBitmap = SelectObject(dc, bitmap);
				const auto previousFont = SelectObject(dc, font);

				if (previousBitmap == nullptr || previousBitmap == HGDI_ERROR || previousFont == nullptr || previousFont == HGDI_ERROR)
					return false;

				pixels = static_cast<std::uint32_t*>(bits);
				SetBkMode(dc, TRANSPARENT);
				SetTextColor(dc, RGB(225, 238, 249));

				D3D11_TEXTURE2D_DESC description{ };
				description.Width = Width;
				description.Height = Height;
				description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
				description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				ready = SUCCEEDED(device->CreateTexture2D(&description, nullptr, &texture)) && SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &image));

				return ready;
			}

			void ResetSamples()
			{
				previousFrame = sampleStart = { };
				frames = 0;
				lastMilliseconds = peakMilliseconds = 0;
			}

			void Refresh(ID3D11DeviceContext* context, const char* world, const char* hud, int logicalWidth, int logicalHeight, UINT outputWidth, UINT outputHeight, bool vsync, bool verify)
			{
				const auto now = Clock::now();
				const bool first = previousFrame == Clock::time_point{ };

				if (first)
				{
					sampleStart = now;
				}
				else
				{
					lastMilliseconds = std::chrono::duration<double, std::milli>(now - previousFrame).count();
					peakMilliseconds = (std::max)(peakMilliseconds, lastMilliseconds);
					++frames;
				}

				previousFrame = now;
				const auto elapsed = std::chrono::duration<double, std::milli>(now - sampleStart).count();

				if (!first && elapsed < 250.0)
				{

					return;
				}

				char timing[96];

				if (frames != 0 && elapsed > 0)
				{
					std::snprintf(timing, sizeof(timing), "FPS %6.1f   Frame %6.2f ms\nAvg %6.2f ms   Peak %6.2f ms", 1000.0 * frames / elapsed, lastMilliseconds, elapsed / frames, peakMilliseconds);
				}
				else
				{
					std::snprintf(timing, sizeof(timing), "FPS    ---   Frame    --- ms\nAvg    --- ms   Peak    --- ms");
				}

				char text[256];
				std::snprintf(text, sizeof(text), "%s\nWorld %-5s   HUD %s\n%dx%d  ->  %ux%u\nVSync %s   Verify %s", timing, world, hud, logicalWidth, logicalHeight, outputWidth, outputHeight, vsync ? "on" : "off", verify ? "on" : "off");
				std::fill_n(pixels, Width * Height, 0x00111A24u);
				RECT bounds{ 10, 8, Width - 10, Height - 7 };
				DrawTextA(dc, text, -1, &bounds, DT_LEFT | DT_TOP | DT_NOPREFIX);
				GdiFlush();
				ID3D11ShaderResourceView* empty = nullptr;
				context->PSSetShaderResources(0, 1, &empty);
				context->UpdateSubresource(texture, 0, nullptr, pixels, Width * sizeof(std::uint32_t), 0);
				sampleStart = now;
				frames = 0;
				peakMilliseconds = 0;
			}
		};

		std::unique_ptr<NRemaster::Rendering::CTerrainRenderer> terrain;
		std::unique_ptr<NRemaster::Rendering::CSpriteRenderer> sprites;
		bool hardwareDevice = false;
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;

		struct SMarker
		{
			Microsoft::WRL::ComPtr<ID3D11Query> query;
			std::chrono::steady_clock::time_point submitted;
			std::uint64_t serial = 0;
			std::uint64_t frame = 0;
		};

		std::vector<SMarker> markers;
		std::uint64_t markerSerial = 0;
		bool profilePresent = false;

		void ResetMarkers()
		{
			markers.clear();
			markerSerial = 0;
		}

		void DisableMarkers(HRESULT status)
		{
			profilePresent = false;
			ResetMarkers();
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "present_probe_unavailable", "revision=46 HRESULT=0x%08X", static_cast<unsigned>(status));
		}

		// Count earlier frames only. The current frame has its own ready flags.
		// Keep every outstanding marker until completion, even across a long Present.
		void PollMarkers(int& previous, int& current, int& pending, double& oldest, std::uint64_t& oldestFrame)
		{
			const auto now = std::chrono::steady_clock::now();
			previous = markerSerial > 1 ? 1 : -1;
			current = 1;
			pending = 0;
			oldest = 0;

			for (auto& marker : markers)
			{
				if (!marker.serial)
					continue;

				const auto result = context->GetData(marker.query.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (FAILED(result))
				{
					previous = current = pending = -1;
					oldest = -1;
					oldestFrame = 0;
					DisableMarkers(result);

					return;
				}

				if (result == S_OK)
				{
					marker.serial = 0;
					continue;
				}

				if (marker.serial == markerSerial)
				{
					current = 0;
					continue;
				}

				if (marker.serial == markerSerial - 1)
					previous = 0;

				++pending;
				const auto age = std::chrono::duration<double, std::milli>(now - marker.submitted).count();

				if (age > oldest)
				{
					oldest = age;
					oldestFrame = marker.frame;
				}
			}
		}

		void BeginProbe(NRemaster::Rendering::SPresentProfile& profile)
		{
			if (!profilePresent)
				return;

			NRemaster::Rendering::CFramePhaseScope probe(NRemaster::Rendering::EFramePhase::PresentProbe);
			auto slot = std::find_if(markers.begin(), markers.end(), [](const SMarker& marker)
			                         {

				                         return !marker.serial;
			                         });

			if (slot == markers.end())
			{
				try
				{
					markers.emplace_back();
				}
				catch (const std::bad_alloc&)
				{
					DisableMarkers(E_OUTOFMEMORY);

					return;
				}

				slot = markers.end() - 1;
				const D3D11_QUERY_DESC query{ D3D11_QUERY_EVENT, 0 };
				const auto status = device->CreateQuery(&query, slot->query.GetAddressOf());

				if (FAILED(status))
				{
					DisableMarkers(status);

					return;
				}
			}

			DXGI_FRAME_STATISTICS stats{ };

			if (swapChain->GetFrameStatistics(&stats) == S_OK)
				profile.displayedBefore = stats.PresentCount;

			profile.marker = ++markerSerial;
			slot->serial = markerSerial;
			slot->frame = NRemaster::Rendering::CurrentProfileFrame();
			slot->submitted = std::chrono::steady_clock::now();
			context->End(slot->query.Get());
			PollMarkers(profile.previousBefore, profile.currentBefore, profile.pendingBefore, profile.oldestBefore, profile.oldestFrameBefore);
		}

		void EndProbe(NRemaster::Rendering::SPresentProfile& profile)
		{
			if (!profilePresent)
			{

				return;
			}

			NRemaster::Rendering::CFramePhaseScope probe(NRemaster::Rendering::EFramePhase::PresentProbe);
			PollMarkers(profile.previousAfter, profile.currentAfter, profile.pendingAfter, profile.oldestAfter, profile.oldestFrameAfter);
			UINT last = 0;

			if (swapChain->GetLastPresentCount(&last) == S_OK)
				profile.presentId = last;

			DXGI_FRAME_STATISTICS stats{ };
			const auto result = swapChain->GetFrameStatistics(&stats);
			profile.statisticsStatus = static_cast<std::uint32_t>(result);

			if (result == S_OK)
				profile.displayedAfter = stats.PresentCount;
		}

		IDXGISwapChain1* swapChain = nullptr;
		UINT swapChainFlags = 0;
		bool vsync = true;
		ID3D11RenderTargetView* target = nullptr;
		ID3D11Texture2D* texture = nullptr;
		ID3D11ShaderResourceView* image = nullptr;
		UINT frameWidth = 0;
		UINT frameHeight = 0;
		ID3D11VertexShader* vertexShader = nullptr;
		ID3D11PixelShader* pixelShader = nullptr;
		ID3D11PixelShader* hudShader = nullptr;
		ID3D11PixelShader* packedShader = nullptr;
		SPackedSurface packedWorld, packedHud;
		SRenderInfo renderInfo;
		bool showRenderInfo = false, verifyRenderInfo = false;
		std::uint32_t diagnosticHardwareFrames = 0;
		std::uint32_t diagnosticHardwareHudFrames = 0;
		ID3D11BlendState* hudBlend = nullptr;
		ID3D11Texture2D* hudTexture = nullptr;
		ID3D11ShaderResourceView* hudImage = nullptr;
		UINT hudWidth = 0;
		UINT hudHeight = 0;
		ID3D11SamplerState* pointSampler = nullptr;
		ID3D11SamplerState* linearSampler = nullptr;
		UINT targetWidth = 0;
		UINT targetHeight = 0;
		ULONGLONG diagnosticWindowStart = 0;
		std::uint32_t diagnosticFrames = 0;

		void ResetPresentationSamples()
		{
			ResetMarkers();
			diagnosticWindowStart = 0;
			diagnosticFrames = 0;
			diagnosticHardwareFrames = 0;
			diagnosticHardwareHudFrames = 0;
			renderInfo.ResetSamples();
		}
	};

	// Replaces the exclusive DirectDraw startup at Windows 0047ABDC..0047B056.
	bool CDisplay::StartUp(HWND windowHandle, std::int32_t width, std::int32_t height, std::int32_t depth)
	{
		mWindowHandle = windowHandle;
		// Legacy bitmap inputs still need RGB565 conversion; output is always 32-bit.
		NXBasics::g16BitPixelConverter->SetColorMasks(0xF800, 0x07E0, 0x001F);
		NXBasics::g32BitPixelConverter->SetColorMasks(0x00FF0000, 0x0000FF00, 0x000000FF);

		if (!SetDisplayMode(width, height, depth))
			return false;

		if (CreateGraphics())
			return true;

		ShutDown();

		return false;
	}

	bool CDisplay::CreateGraphics()
	{
		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "device_create", "logical=%dx%d depth=%d fullscreen=%u", mWidth, mHeight, mDepth, mFullscreen);
		void* memory = NXBasics::Runtime_Allocate(sizeof(SGraphics));

		if (memory == nullptr)
			return false;

		mGraphics = ::new (memory) SGraphics();
		auto& graphics = *mGraphics;
		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		if (properties != nullptr)
		{
			graphics.vsync = properties->Property_GetIntegerValue("gfx_vsync", 1) != 0;
			graphics.showRenderInfo = properties->Property_GetIntegerValue("gfx_render_info") != 0;
			graphics.verifyRenderInfo = properties->Property_GetIntegerValue("gfx_renderer_verify") != 0;
		}

		const bool profileFrames = properties != nullptr && properties->Property_GetIntegerValue("gfx_frame_profile") != 0;
		NRemaster::Rendering::EnableFrameProfile(profileFrames);
		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "frame_profile_status", "revision=46 enabled=%u verify=%u overlay=%u vsync=%u%s", static_cast<unsigned>(profileFrames), static_cast<unsigned>(graphics.verifyRenderInfo), static_cast<unsigned>(graphics.showRenderInfo), static_cast<unsigned>(graphics.vsync), profileFrames ? "" : " enable_with=-gfx_frame_profile:1");

		constexpr D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
		HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &graphics.device, nullptr, &graphics.context);
		graphics.hardwareDevice = SUCCEEDED(result);

		if (FAILED(result))
		{
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "hardware_device_failed", "HRESULT=0x%08X; trying WARP", static_cast<unsigned>(result));
			Release(graphics.context);
			Release(graphics.device);
			result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &graphics.device, nullptr, &graphics.context);
		}

		if (!CheckGraphics(result))
			return false;

		if (NRemaster::Logging::Enabled(NRemaster::Logging::ECategory::Renderer))
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "device_ready", "feature_level=0x%X", static_cast<unsigned>(graphics.device->GetFeatureLevel()));

		graphics.profilePresent = profileFrames && NRemaster::Logging::Enabled(NRemaster::Logging::ECategory::Renderer);

		IDXGIDevice* dxgiDevice = nullptr;
		IDXGIAdapter* adapter = nullptr;
		IDXGIFactory2* factory = nullptr;
		result = graphics.device->QueryInterface(IID_PPV_ARGS(&dxgiDevice));

		if (SUCCEEDED(result))
			result = dxgiDevice->GetAdapter(&adapter);

		if (SUCCEEDED(result))
			result = adapter->GetParent(IID_PPV_ARGS(&factory));

		if (SUCCEEDED(result))
		{
			// Tearing support must be requested at creation even if VSync is initially on.
			IDXGIFactory5* capabilities = nullptr;

			if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&capabilities))))
			{
				BOOL allowTearing = FALSE;

				if (SUCCEEDED(capabilities->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))) && allowTearing)
					graphics.swapChainFlags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

				Release(capabilities);
			}

			DXGI_SWAP_CHAIN_DESC1 description{ };
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.SampleDesc.Count = 1;
			description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			description.BufferCount = 2;
			description.Scaling = DXGI_SCALING_STRETCH;
			description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			description.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
			description.Flags = graphics.swapChainFlags;
			result = factory->CreateSwapChainForHwnd(graphics.device, mWindowHandle, &description, nullptr, nullptr, &graphics.swapChain);

			if (FAILED(result) && graphics.swapChainFlags != 0)
			{
				graphics.swapChainFlags = 0;
				description.Flags = 0;
				result = factory->CreateSwapChainForHwnd(graphics.device, mWindowHandle, &description, nullptr, nullptr, &graphics.swapChain);
			}

			if (SUCCEEDED(result))
				result = factory->MakeWindowAssociation(mWindowHandle, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
		}

		Release(factory);
		Release(adapter);
		Release(dxgiDevice);

		if (!CheckGraphics(result))
			return false;

		if (!CheckGraphics(graphics.device->CreateVertexShader(gPresentationShaderVS, sizeof(gPresentationShaderVS), nullptr, &graphics.vertexShader)))
			return false;

		if (!CheckGraphics(graphics.device->CreatePixelShader(gPresentationShaderPS, sizeof(gPresentationShaderPS), nullptr, &graphics.pixelShader)))
			return false;

		if (!CheckGraphics(graphics.device->CreatePixelShader(gPresentationShaderHudPS, sizeof(gPresentationShaderHudPS), nullptr, &graphics.hudShader)))
			return false;

		CheckGraphics(graphics.device->CreatePixelShader(gPackedPresentationShaderPS, sizeof(gPackedPresentationShaderPS), nullptr, &graphics.packedShader));

		D3D11_BLEND_DESC blend{ };
		blend.RenderTarget[0].BlendEnable = TRUE;
		blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
		blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

		if (!CheckGraphics(graphics.device->CreateBlendState(&blend, &graphics.hudBlend)))
			return false;

		D3D11_SAMPLER_DESC sampler{ };
		sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
		sampler.MaxAnisotropy = 1;
		sampler.MaxLOD = D3D11_FLOAT32_MAX;

		if (!CheckGraphics(graphics.device->CreateSamplerState(&sampler, &graphics.pointSampler)))
			return false;

		sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;

		return CheckGraphics(graphics.device->CreateSamplerState(&sampler, &graphics.linearSampler)) && CreateFrameTexture() && ResizeTarget();
	}

	void CDisplay::ReleaseGraphics()
	{
		if (mGraphics == nullptr)
		{

			return;
		}

		UseSoftwareFrame();
		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "device_release", "logical=%dx%d", mWidth, mHeight);
		auto& graphics = *mGraphics;
		graphics.terrain.reset();
		graphics.sprites.reset();
		NRemaster::Rendering::EnableFrameProfile(false);

		if (graphics.context != nullptr)
			graphics.context->ClearState();

		graphics.packedWorld.Reset();
		graphics.packedHud.Reset();
		graphics.ResetMarkers();
		Release(graphics.packedShader);
		Release(graphics.linearSampler);
		Release(graphics.pointSampler);
		Release(graphics.hudImage);
		Release(graphics.hudTexture);
		Release(graphics.hudBlend);
		Release(graphics.hudShader);
		Release(graphics.pixelShader);
		Release(graphics.vertexShader);
		Release(graphics.image);
		Release(graphics.texture);
		Release(graphics.target);
		Release(graphics.swapChain);
		// Flush deferred destruction before a replacement flip swapchain uses this HWND.

		if (graphics.context != nullptr)
			graphics.context->Flush();

		Release(graphics.context);
		Release(graphics.device);
		graphics.~SGraphics();
		NXBasics::Runtime_Free(mGraphics);
		mGraphics = nullptr;
	}

	NRemaster::Rendering::CTerrainRenderer* CDisplay::GetTerrainRenderer()
	{
		if (mGraphics == nullptr || !mGraphics->hardwareDevice)
			return nullptr;

		if (mGraphics->terrain == nullptr)
		{
			try
			{
				mGraphics->terrain = std::make_unique<NRemaster::Rendering::CTerrainRenderer>(mGraphics->device, mGraphics->context);
			}
			catch (const std::bad_alloc&)
			{
				return nullptr;
			}
		}

		return mGraphics->terrain.get();
	}

	NRemaster::Rendering::CSpriteRenderer* CDisplay::GetSpriteRenderer()
	{
		if (mGraphics == nullptr || !mGraphics->hardwareDevice)
			return nullptr;

		if (mGraphics->sprites == nullptr)
		{
			try
			{
				mGraphics->sprites = std::make_unique<NRemaster::Rendering::CSpriteRenderer>(mGraphics->device, mGraphics->context);
			}
			catch (const std::bad_alloc&)
			{
				return nullptr;
			}
		}

		return mGraphics->sprites.get();
	}

	void CDisplay::ShutDown()
	{
		ReleaseGraphics();
		delete mHardwareFrameBitmap;
		mHardwareFrameBitmap = nullptr;
		mHardwareFrame = false;
		ReleaseFrameBuffer();
	}

	bool CDisplay::CreateFrameTexture()
	{
		auto& graphics = *mGraphics;
		ID3D11ShaderResourceView* empty = nullptr;
		graphics.context->PSSetShaderResources(0, 1, &empty);
		Release(graphics.image);
		Release(graphics.texture);
		D3D11_TEXTURE2D_DESC description{ };
		description.Width = mVideoActive ? mVideoFrame->GetRectangle().width : mWidth;
		description.Height = mVideoActive ? mVideoFrame->GetRectangle().height : mHeight;
		description.MipLevels = description.ArraySize = 1;
		description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		description.SampleDesc.Count = 1;
		description.Usage = D3D11_USAGE_DYNAMIC;
		description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		if (!CheckGraphics(graphics.device->CreateTexture2D(&description, nullptr, &graphics.texture)) || !CheckGraphics(graphics.device->CreateShaderResourceView(graphics.texture, nullptr, &graphics.image)))
			return false;

		graphics.frameWidth = description.Width;
		graphics.frameHeight = description.Height;
		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "frame_texture", "size=%ux%u video=%u", graphics.frameWidth, graphics.frameHeight, mVideoActive);

		return true;
	}

	bool CDisplay::SetVSync(bool enabled)
	{
		if (mGraphics != nullptr && mGraphics->vsync != enabled)
		{
			mGraphics->vsync = enabled;
			mGraphics->ResetPresentationSamples();
			NRemaster::Rendering::ResetFrameProfile();
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "vsync_changed", "enabled=%u", static_cast<unsigned>(enabled));
		}

		return true;
	}

	bool CDisplay::ResizeTarget()
	{
		RECT client{ };

		if (!GetClientRect(mWindowHandle, &client) || client.right == 0 || client.bottom == 0)
			return false;

		auto& graphics = *mGraphics;

		if (graphics.target != nullptr && graphics.targetWidth == static_cast<UINT>(client.right) && graphics.targetHeight == static_cast<UINT>(client.bottom))
			return true;

		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "target_resize", "old=%ux%u new=%ldx%ld", graphics.targetWidth, graphics.targetHeight, client.right, client.bottom);
		graphics.context->OMSetRenderTargets(0, nullptr, nullptr);
		Release(graphics.target);

		graphics.ResetMarkers();

		if (!CheckGraphics(graphics.swapChain->ResizeBuffers(0, client.right, client.bottom, DXGI_FORMAT_UNKNOWN, graphics.swapChainFlags)))
			return false;

		ID3D11Texture2D* buffer = nullptr;
		HRESULT result = graphics.swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer));

		if (SUCCEEDED(result))
			result = graphics.device->CreateRenderTargetView(buffer, nullptr, &graphics.target);

		Release(buffer);
		graphics.targetWidth = client.right;
		graphics.targetHeight = client.bottom;

		return CheckGraphics(result);
	}

	// Replaces Windows 0047B38E. Only the logical frame is resized here.
	bool CDisplay::SetDisplayMode(std::int32_t width, std::int32_t height, std::int32_t depth)
	{
		if (!IsSupportedMode(width, height, depth))
			return false;

		UseSoftwareFrame();

		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "display_mode", "size=%dx%d depth=%d", width, height, depth);
		mVideoActive = false;

		if (mPixels != nullptr && mWidth == width && mHeight == height && mDepth == depth)
			return true;

		if (!ResizeFrameBuffer(width, height, depth))
			return false;

		NRemaster::Rendering::ResetFrameProfile();

		if (mGraphics)
			mGraphics->ResetMarkers();

		return mGraphics == nullptr || CreateFrameTexture();
	}

	void CDisplay::UpdateWindowPlacement()
	{
		MONITORINFO monitor{ sizeof(monitor) };

		if (!GetMonitorInfoW(MonitorFromWindow(mWindowHandle, MONITOR_DEFAULTTONEAREST), &monitor))
		{

			return;
		}
		// Initial visibility belongs to ShowWindow, so the shell sees the first show.
		const LONG_PTR visibleStyle = GetWindowLongPtrW(mWindowHandle, GWL_STYLE) & WS_VISIBLE;

		if (mFullscreen)
		{
			SetWindowLongPtrW(mWindowHandle, GWL_STYLE, WS_POPUP | visibleStyle);
			SetWindowPos(mWindowHandle, HWND_NOTOPMOST, monitor.rcMonitor.left, monitor.rcMonitor.top, monitor.rcMonitor.right - monitor.rcMonitor.left, monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
		}
		else
		{
			RECT bounds = mWindowedRectangle;
			// Topology changes should preserve the live decorated-window rectangle.

			if ((GetWindowLongPtrW(mWindowHandle, GWL_STYLE) & WS_CAPTION) != 0 && GetWindowRect(mWindowHandle, &bounds))
				mHasWindowedPlacement = true;

			SetWindowLongPtrW(mWindowHandle, GWL_STYLE, WS_OVERLAPPEDWINDOW | visibleStyle);

			if (!mHasWindowedPlacement)
			{
				bounds = { 0, 0, mWidth, mHeight };
				AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForWindow(mWindowHandle));
				const LONG width = (std::min)(bounds.right - bounds.left, monitor.rcWork.right - monitor.rcWork.left);
				const LONG height = (std::min)(bounds.bottom - bounds.top, monitor.rcWork.bottom - monitor.rcWork.top);
				bounds.left = monitor.rcWork.left + (monitor.rcWork.right - monitor.rcWork.left - width) / 2;
				bounds.top = monitor.rcWork.top + (monitor.rcWork.bottom - monitor.rcWork.top - height) / 2;
				bounds.right = bounds.left + width;
				bounds.bottom = bounds.top + height;
			}

			const LONG width = (std::min)(bounds.right - bounds.left, monitor.rcWork.right - monitor.rcWork.left);
			const LONG height = (std::min)(bounds.bottom - bounds.top, monitor.rcWork.bottom - monitor.rcWork.top);
			bounds.left = (std::clamp)(bounds.left, monitor.rcWork.left, monitor.rcWork.right - width);
			bounds.top = (std::clamp)(bounds.top, monitor.rcWork.top, monitor.rcWork.bottom - height);
			SetWindowPos(mWindowHandle, HWND_NOTOPMOST, bounds.left, bounds.top, width, height, SWP_FRAMECHANGED | SWP_NOACTIVATE);
		}
	}

	bool CDisplay::ToggleFullscreen()
	{
		if (!mFullscreen)
			mHasWindowedPlacement = GetWindowRect(mWindowHandle, &mWindowedRectangle) != FALSE;

		mFullscreen = !mFullscreen;
		UpdateWindowPlacement();
		auto* application = CApplication::sTheObjectPtr;

		if (application != nullptr && application->fullscreenToggledCallback != nullptr)
			application->fullscreenToggledCallback();

		if (auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr)
			mouse->Callback_FullscreenToggled(mFullscreen);

		return true;
	}

	NRemaster::Rendering::SViewport CDisplay::GetPresentationViewport() const
	{
		RECT client{ };

		if (!mWindowHandle || !GetClientRect(mWindowHandle, &client))
			return { };

		return NRemaster::Rendering::FitFrame(mWidth, mHeight, client.right, client.bottom, mVideoActive);
	}

	std::int32_t CDisplay::GetWindowOffsetX() const
	{
		POINT point{ };
		ClientToScreen(mWindowHandle, &point);

		return point.x;
	}

	std::int32_t CDisplay::GetWindowOffsetY() const
	{
		POINT point{ };
		ClientToScreen(mWindowHandle, &point);

		return point.y;
	}

	void CDisplay::Update()
	{
		if (mPixels == nullptr || IsIconic(mWindowHandle) || !IsWindowVisible(mWindowHandle))
		{
			NRemaster::Rendering::ResetFrameProfile();

			if (mGraphics != nullptr)
				mGraphics->ResetPresentationSamples();

			return;
		}

		if (mGraphics == nullptr)
		{
			if (!CreateGraphics())
			{
				ReleaseGraphics();
				return;
			}
		}

		auto& graphics = *mGraphics;
		const HRESULT deviceStatus = graphics.device->GetDeviceRemovedReason();

		if (FAILED(deviceStatus))
		{
			CheckGraphics(deviceStatus);
			ReleaseGraphics();
			return;
		}

		if (!ResizeTarget())
		{

			return;
		}

		Render(CurrentFrame(), static_cast<int>(graphics.targetWidth), static_cast<int>(graphics.targetHeight));
	}

	bool CDisplay::Draw(const NRemaster::Rendering::SFrame& frame, const NRemaster::Rendering::SViewport& viewportArea)
	{
		NRemaster::Rendering::CFramePhaseScope presentationSetupProfile(NRemaster::Rendering::EFramePhase::PresentationSetup);
		auto& graphics = *mGraphics;
		const int frameWidth = frame.world.width;
		const int frameHeight = frame.world.height;
		ID3D11ShaderResourceView* frameImage = nullptr;

		if (mHardwareFrame && !frame.video)
			frameImage = ConvertHardwareBitmap(mHardwareFrameBitmap, false);

		const bool hardwareWorld = frameImage != nullptr;

		if (hardwareWorld)
		{
			++graphics.diagnosticHardwareFrames;
		}
		else
		{
			UseSoftwareFrame();
			const auto* framePixels = frame.world.pixels;

			if (graphics.frameWidth != static_cast<UINT>(frameWidth) || graphics.frameHeight != static_cast<UINT>(frameHeight) || graphics.image == nullptr)
			{
				if (!CreateFrameTexture())
					return false;
			}

			ID3D11ShaderResourceView* empty = nullptr;
			graphics.context->PSSetShaderResources(0, 1, &empty);
			D3D11_MAPPED_SUBRESOURCE mapped{ };

			if (!CheckGraphics(graphics.context->Map(graphics.texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				return false;

			for (int row = 0; row < frameHeight; ++row)
			{
				std::memcpy(static_cast<std::uint8_t*>(mapped.pData) + row * mapped.RowPitch, framePixels + static_cast<std::size_t>(row) * frame.world.pitch, static_cast<std::size_t>(frameWidth) * 4);
			}

			graphics.context->Unmap(graphics.texture, 0);
			frameImage = graphics.image;
		}

		const bool showHud = frame.hud.pixels != nullptr;
		auto* hudImage = showHud ? ConvertHardwareBitmap(mHudBitmap, true) : nullptr;
		const RECT area{ viewportArea.x, viewportArea.y, viewportArea.x + viewportArea.width, viewportArea.y + viewportArea.height };
		const D3D11_VIEWPORT viewport{ static_cast<float>(area.left), static_cast<float>(area.top), static_cast<float>(area.right - area.left), static_cast<float>(area.bottom - area.top), 0, 1 };
		constexpr float black[4] = { 0, 0, 0, 1 };
		graphics.context->ClearRenderTargetView(graphics.target, black);
		graphics.context->OMSetRenderTargets(1, &graphics.target, nullptr);
		graphics.context->RSSetViewports(1, &viewport);
		graphics.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		graphics.context->VSSetShader(graphics.vertexShader, nullptr, 0);
		graphics.context->PSSetShader(graphics.pixelShader, nullptr, 0);
		graphics.context->PSSetShaderResources(0, 1, &frameImage);
		const LONG outputWidth = area.right - area.left;
		const LONG outputHeight = area.bottom - area.top;
		// Fractional nearest-neighbor scaling gives glyphs uneven pixel widths.
		// Keep exact integer enlargement sharp; interpolate all other scale factors.
		const bool integerScale = viewportArea.IntegerScale(frameWidth, frameHeight);
		ID3D11SamplerState* sampler = !frame.video && integerScale ? graphics.pointSampler : graphics.linearSampler;
		graphics.context->PSSetSamplers(0, 1, &sampler);
		graphics.context->Draw(3, 0);

		if (showHud && !DrawHud(hudImage, frame.hud, viewportArea))
		{

			return false;
		}

		graphics.diagnosticHardwareHudFrames += hudImage != nullptr;

		if (graphics.showRenderInfo)
			DrawRenderInfo(area, hardwareWorld, showHud, hudImage != nullptr);

		const UINT presentFlags = !graphics.vsync && (graphics.swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0 ? DXGI_PRESENT_ALLOW_TEARING : 0u;
		presentationSetupProfile.End();

		NRemaster::Rendering::SPresentProfile present;
		graphics.BeginProbe(present);
		NRemaster::Rendering::CFramePhaseScope presentProfile(NRemaster::Rendering::EFramePhase::Present);
		const HRESULT result = graphics.swapChain->Present(graphics.vsync ? 1u : 0u, presentFlags);
		presentProfile.End();
		graphics.EndProbe(present);

		if (graphics.terrain && graphics.profilePresent)
		{
			NRemaster::Rendering::CFramePhaseScope probe(NRemaster::Rendering::EFramePhase::PresentProbe);
			graphics.terrain->PollTimings();
		}

		if (graphics.sprites)
			graphics.sprites->FinishPresentedFrame(present);

		NRemaster::Rendering::LogFrameProfile(mWidth, mHeight, hardwareWorld, hudImage != nullptr, mVideoActive, graphics.verifyRenderInfo, graphics.vsync, static_cast<std::uint32_t>(result), present);

		if (NRemaster::Logging::Enabled(NRemaster::Logging::ECategory::Renderer))
		{
			const auto now = GetTickCount64();

			if (graphics.diagnosticWindowStart == 0)
				graphics.diagnosticWindowStart = now;

			++graphics.diagnosticFrames;
			const auto elapsed = now - graphics.diagnosticWindowStart;

			if (elapsed >= 5000)
			{
				NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "frame_summary", "frames=%u elapsed_ms=%llu fps=%.2f hardware_frames=%u hardware_hud_frames=%u logical=%dx%d target=%ux%u viewport=%ldx%ld video=%u hud=%u integer_scale=%u vsync=%u tearing=%u present=0x%08X", graphics.diagnosticFrames, static_cast<unsigned long long>(elapsed), static_cast<double>(graphics.diagnosticFrames) * 1000.0 / static_cast<double>(elapsed), graphics.diagnosticHardwareFrames, graphics.diagnosticHardwareHudFrames, mWidth, mHeight, graphics.targetWidth, graphics.targetHeight, outputWidth, outputHeight, mVideoActive, mPresentHud, integerScale, static_cast<unsigned>(graphics.vsync), static_cast<unsigned>(presentFlags != 0), static_cast<unsigned>(result));
				graphics.diagnosticFrames = 0;
				graphics.diagnosticHardwareFrames = 0;
				graphics.diagnosticHardwareHudFrames = 0;
				graphics.diagnosticWindowStart = now;
			}
		}

		if (FAILED(result))
		{
			CheckGraphics(result);
			ReleaseGraphics();
		}

		return SUCCEEDED(result);
	}

	// A screenshot only needs a readback. A software draw also takes over presentation.
	void CDisplay::UseSoftwareFrame()
	{
		ResolveHardwareFrame();
		mHardwareFrame = false;
	}

	void CDisplay::ResolveHardwareFrame() const
	{
		if (!mHardwareFrame || mHardwareFrameBitmap == nullptr || mPixels == nullptr)
		{

			return;
		}

		NRemaster::Rendering::FlushHardwareSprites(mHardwareFrameBitmap, "frame_cpu_resolve");

		for (int y = 0; y < mHeight; ++y)
		{
			std::memcpy(mPixels + static_cast<std::size_t>(y) * mWidth, mHardwareFrameBitmap->GetUnclippedPixelPtr(0, y), static_cast<std::size_t>(mWidth) * 4);
		}
	}

	bool CDisplay::CaptureHardwareFrame(NXBasics::CBitmap* bitmap)
	{
		if (!NRemaster::Rendering::IsHardwareRendererSelected() || mGraphics == nullptr || !mGraphics->hardwareDevice || mGraphics->packedShader == nullptr || bitmap->mRectangle.width != mWidth || bitmap->mRectangle.height != mHeight)
			return false;

		if (mHardwareFrameBitmap == nullptr || mHardwareFrameBitmap->GetRectangle().width != mWidth || mHardwareFrameBitmap->GetRectangle().height != mHeight)
		{
			void* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NXBasics::CBitmap));

			if (storage == nullptr)
				return false;

			auto* frame = ::new (storage) NXBasics::CBitmap(mWidth, mHeight, 2);
			delete mHardwareFrameBitmap;
			mHardwareFrameBitmap = frame;
		}

		if (!NRemaster::Rendering::TryCopyHardwareBitmap(bitmap, mHardwareFrameBitmap, 0, 0))
			return false;

		mHardwareFrame = true;

		return true;
	}

	ID3D11ShaderResourceView* CDisplay::ConvertHardwareBitmap(NXBasics::CBitmap* bitmap, bool hud)
	{
		auto& graphics = *mGraphics;

		if (!NRemaster::Rendering::IsHardwareRendererSelected() || graphics.sprites == nullptr || graphics.packedShader == nullptr)
			return nullptr;

		auto* image = graphics.sprites->GetBitmapImage(bitmap, hud);

		if (image == nullptr)
			return nullptr;

		ID3D11ShaderResourceView* empty = nullptr;
		graphics.context->PSSetShaderResources(0, 1, &empty);
		graphics.context->OMSetRenderTargets(0, nullptr, nullptr);

		auto& surface = hud ? graphics.packedHud : graphics.packedWorld;
		const auto width = static_cast<UINT>(hud ? mHudWidth : mWidth);
		const auto height = static_cast<UINT>(hud ? mHudHeight : mHeight);

		if (surface.width != width || surface.height != height || surface.image == nullptr)
		{
			surface.Reset();
			D3D11_TEXTURE2D_DESC description{ };
			description.Width = width;
			description.Height = height;
			description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
			description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

			if (!CheckGraphics(graphics.device->CreateTexture2D(&description, nullptr, &surface.texture)) || !CheckGraphics(graphics.device->CreateRenderTargetView(surface.texture, nullptr, &surface.target)) || !CheckGraphics(graphics.device->CreateShaderResourceView(surface.texture, nullptr, &surface.image)))
				return nullptr;

			surface.width = width;
			surface.height = height;
		}

		const D3D11_VIEWPORT viewport{ 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1 };
		graphics.context->OMSetRenderTargets(1, &surface.target, nullptr);
		graphics.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
		graphics.context->RSSetViewports(1, &viewport);
		graphics.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		graphics.context->VSSetShader(graphics.vertexShader, nullptr, 0);
		graphics.context->PSSetShader(graphics.packedShader, nullptr, 0);
		graphics.context->PSSetShaderResources(0, 1, &image);
		graphics.context->Draw(3, 0);
		graphics.context->PSSetShaderResources(0, 1, &empty);
		graphics.context->OMSetRenderTargets(0, nullptr, nullptr);

		return surface.image;
	}

	bool CDisplay::DrawHud(ID3D11ShaderResourceView* image, const NRemaster::Rendering::SPlane& hud, const NRemaster::Rendering::SViewport& area)
	{
		auto& graphics = *mGraphics;
		ID3D11ShaderResourceView* empty = nullptr;
		graphics.context->PSSetShaderResources(0, 1, &empty);

		if (image == nullptr)
		{
			NRemaster::Rendering::FlushHardwareSprites(mHudBitmap, "hud_present");

			if (graphics.hudWidth != static_cast<UINT>(hud.width) || graphics.hudHeight != static_cast<UINT>(hud.height) || graphics.hudImage == nullptr)
			{
				Release(graphics.hudImage);
				Release(graphics.hudTexture);
				D3D11_TEXTURE2D_DESC description{ };
				description.Width = hud.width;
				description.Height = hud.height;
				description.MipLevels = description.ArraySize = 1;
				description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
				description.SampleDesc.Count = 1;
				description.Usage = D3D11_USAGE_DYNAMIC;
				description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				description.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

				if (!CheckGraphics(graphics.device->CreateTexture2D(&description, nullptr, &graphics.hudTexture)))
					return false;

				if (!CheckGraphics(graphics.device->CreateShaderResourceView(graphics.hudTexture, nullptr, &graphics.hudImage)))
					return false;

				graphics.hudWidth = hud.width;
				graphics.hudHeight = hud.height;
			}

			D3D11_MAPPED_SUBRESOURCE mapped{ };

			if (!CheckGraphics(graphics.context->Map(graphics.hudTexture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				return false;

			for (int row = 0; row < hud.height; ++row)
			{
				std::memcpy(static_cast<std::uint8_t*>(mapped.pData) + row * mapped.RowPitch, hud.pixels + static_cast<std::size_t>(row) * hud.pitch, static_cast<std::size_t>(hud.width) * 4);
			}

			graphics.context->Unmap(graphics.hudTexture, 0);
			image = graphics.hudImage;
		}

		const bool integerScale = area.IntegerScale(hud.width, hud.height);
		ID3D11SamplerState* sampler = integerScale ? graphics.pointSampler : graphics.linearSampler;
		graphics.context->PSSetSamplers(0, 1, &sampler);
		graphics.context->PSSetShader(graphics.hudShader, nullptr, 0);
		graphics.context->PSSetShaderResources(0, 1, &image);
		graphics.context->OMSetBlendState(graphics.hudBlend, nullptr, 0xFFFFFFFF);
		graphics.context->Draw(3, 0);
		graphics.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

		return true;
	}

	void CDisplay::DrawRenderInfo(const RECT& area, bool hardwareWorld, bool showHud, bool hardwareHud)
	{
		auto& graphics = *mGraphics;
		auto& panel = graphics.renderInfo;
		constexpr int horizontalSpace = SGraphics::SRenderInfo::Width + 2 * SGraphics::SRenderInfo::Margin;
		constexpr int verticalSpace = SGraphics::SRenderInfo::Height + 2 * SGraphics::SRenderInfo::Margin;

		if (area.right - area.left < horizontalSpace || area.bottom - area.top < verticalSpace)
		{
			panel.ResetSamples();

			return;
		}

		if (!panel.Initialize(graphics.device))
		{

			return;
		}

		const char* world = mVideoActive ? "Video" : hardwareWorld ? "GPU"
		                                                           : "CPU";
		const char* hud = !showHud ? "Off" : hardwareHud ? "GPU"
		                                                 : "CPU";
		const int sourceWidth = mVideoActive ? mVideoFrame->GetRectangle().width : mWidth;
		const int sourceHeight = mVideoActive ? mVideoFrame->GetRectangle().height : mHeight;
		panel.Refresh(graphics.context, world, hud, sourceWidth, sourceHeight, graphics.targetWidth, graphics.targetHeight, graphics.vsync, graphics.verifyRenderInfo);
		constexpr int margin = SGraphics::SRenderInfo::Margin;
		constexpr int width = SGraphics::SRenderInfo::Width, height = SGraphics::SRenderInfo::Height;
		const D3D11_VIEWPORT viewport{ static_cast<float>(area.right - margin - width), static_cast<float>(area.top + margin), static_cast<float>(width), static_cast<float>(height), 0, 1 };
		graphics.context->RSSetViewports(1, &viewport);
		graphics.context->PSSetSamplers(0, 1, &graphics.pointSampler);
		graphics.context->PSSetShader(graphics.pixelShader, nullptr, 0);
		graphics.context->PSSetShaderResources(0, 1, &panel.image);
		graphics.context->Draw(3, 0);
		ID3D11ShaderResourceView* empty = nullptr;
		graphics.context->PSSetShaderResources(0, 1, &empty);
	}
}