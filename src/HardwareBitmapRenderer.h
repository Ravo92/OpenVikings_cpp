#pragma once

#include "XBasicTypes.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11UnorderedAccessView;
struct ID3D11ShaderResourceView;

namespace NXBasics
{
	class CBitmap;
}

namespace NRemaster::Rendering
{
	enum class EBitmapImageMode;

	struct SBitmapTarget
	{
		NXBasics::CBitmap* root = nullptr;
		NXBasics::SRectangle view{ 0, 0, 0, 0 };
		unsigned pixelBytes = 0;
		ID3D11Texture2D* texture = nullptr;
		ID3D11UnorderedAccessView* output = nullptr;
		ID3D11ShaderResourceView* image = nullptr;
	};

	struct SDrawAreaCounts
	{
		std::size_t total = 0;
		std::size_t hud = 0;
		std::size_t highColor = 0;
	};

	// Immutable data is retained and charged once per replay group, even across multiple callbacks.
	struct SReplayAsset
	{
		std::shared_ptr<const void> owner;
		std::size_t bytes;
	};

	struct SReplayInfo
	{
		std::size_t commands = 1;
		SDrawAreaCounts drawArea;
		std::size_t terrain = 0;
		std::size_t darken = 0;
		std::size_t hudSprites = 0;
		std::size_t textCommands = 0;
		std::size_t hudShadedAlpha = 0;
		std::size_t timeMasks = 0;
		std::size_t batchedTileFills = 0;
		std::size_t doubleByteNormal = 0;
		std::size_t batchedBitmapImages = 0;
		std::size_t minimapCopies = 0;
		std::size_t minimapFrameBlends = 0;
		std::size_t colourKeyedCopies = 0;
		std::size_t extraBytes = 0;
		std::vector<SReplayAsset> assets;
		const NXBasics::CBitmap* sourceRoot = nullptr;
		std::size_t hudClears = 0;
		std::size_t halfSizeCopies = 0, narrowHalfSizeCopies = 0, sharedHalfSizeCopies = 0;
		std::size_t wrappedCopyGroups = 0;
		bool retirable = false;
		bool replacesTarget = false;
		bool frameCapture = false;
	};

	// Shared by the two pixel submitters and journal replay.
	class CSoftwareScope
	{
	  public:
		CSoftwareScope();
		~CSoftwareScope();
		CSoftwareScope(const CSoftwareScope&) = delete;
		CSoftwareScope& operator=(const CSoftwareScope&) = delete;

	  private:
		bool mPrevious;
	};

	// Internal GPU/CPU coherence service. Its owner suppresses drawing interception
	// while calling it, including during the stored original-software replay callbacks.
	class CBitmapRenderer
	{
	  public:
		CBitmapRenderer(ID3D11Device* device, ID3D11DeviceContext* context);
		~CBitmapRenderer();
		bool IsUsable() const;
		unsigned BufferElements(unsigned stride) const;
		std::size_t AvailableCacheBytes() const;
		bool ResolveDrawTarget(const NXBasics::CBitmap* bitmap, SBitmapTarget& target) const;
		bool CanSnapshotTile(const NXBasics::CBitmap* source, const NXBasics::CBitmap* destination) const;
		bool CanSnapshotImage(const NXBasics::CBitmap* source, const NXBasics::CBitmap* destination, EBitmapImageMode mode) const;
		bool Tracks(const NXBasics::CBitmap* bitmap) const;
		void BeginPass();
		bool Prepare(NXBasics::CBitmap* bitmap, SBitmapTarget& target, bool allowSpecialTarget = false);
		bool Commit(const SBitmapTarget& target, const NXBasics::SRectangle& dirty, std::function<void()> replay, const SReplayInfo& info = { });
		bool Copy(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, bool halfSize);
		bool CopyWrapped(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, const NXBasics::SRectangle& window, bool zoomDrawing);
		bool Tile(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y);
		bool DrawBitmapImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey);
		bool ClearHud(NXBasics::CBitmap* bitmap, unsigned colour);
		void CpuAccess(const NXBasics::CBitmap* bitmap, const char* reason);
		void ReleaseBitmap(const NXBasics::CBitmap* bitmap);
		bool Checkpoint(const char* reason);
		bool CheckpointIfFull();
		void Recover(const char* reason);
		ID3D11ShaderResourceView* GetImage(NXBasics::CBitmap* bitmap, bool allowHud);

	  private:
		struct SState;
		std::unique_ptr<SState> mState;
		bool MaintainJournal(std::size_t commands, std::size_t bytes, const std::vector<SReplayAsset>* assets = nullptr, bool atPresentation = false);
		bool FinishPendingCheckpoint(bool waitForStaging = false, bool atPresentation = false);
	};
}