#include "GameProfile.h"
#include "VideoPlayer.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
	int Exercise()
	{
		// One synthetic 8x8 BIKb keyframe, 25 fps, with no audio tracks.
		constexpr std::uint32_t movie[] = {
			0x624b4942, 100, 1, 60, 1, 8, 8, 25, 1, 0, 0, 48 | 1,
			0x2a001, 0x28, 0, 0, 0,
			0x2a001, 0x20, 0, 0, 0,
			0x2a001, 0x20, 0, 0, 0
		};
		static_assert(sizeof(movie) == 108);
		std::ofstream out("One Frame.BIK", std::ios::binary);
		out.write(reinterpret_cast<const char*>(movie), sizeof(movie));
		out.close();

		if (!out)
			return 1;

		NRemaster::gGameVariant = NRemaster::EGameVariant::Cultures2;
		NVideo::CVideoPlayer player;

		if (player.Open("missing.bik", true) || player.IsPlaying())
			return 2;

		if (!player.Open("one frame.BIK", true) || player.IsPlaying())
			return 3;

		for (int pass = 0; pass < 2; ++pass)
		{
			player.Start();

			if (!player.IsPlaying())
				return 4;

			player.Stop();

			if (player.IsPlaying())
				return 5;
		}

		player.Start();

		if (!player.IsPlaying() || player.Open("missing.bik", false) || player.IsPlaying())
			return 6;

		player.Start();

		return player.IsPlaying() ? 7 : 0;
	}
}

int main()
{
	namespace fs = std::filesystem;
	const auto previous = fs::current_path();
	const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
	const auto directory = fs::temp_directory_path() / ("ov-video-" + std::to_string(stamp));

	if (!fs::create_directory(directory))
		return 8;

	fs::current_path(directory);
	const int result = Exercise();
	fs::current_path(previous);
	fs::remove_all(directory);

	return NVideo::CVideoPlayer::sTheObjectPtr ? 9 : result;
}