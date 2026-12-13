#include "GameProfile.h"
#include "VideoPlayer.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"

#include <chrono>
#include <thread>

static int Exercise(NXSys2DApp::CApplication& app, const char* path)
{
	NVideo::CVideoPlayer player;
	player.Start();

	if (NVideo::CVideoPlayer::sTheObjectPtr != &player || player.IsPlaying() || player.Update(app.GetDisplay()))
		return 6;

	for (bool audio : { false, true })
	{
		if (!player.Open(path, audio) || player.IsPlaying())
			return 2;

		for (int attempt = 0; attempt < 2; ++attempt)
		{
			player.Start();

			if (!player.IsPlaying())
				return 3;

			for (int frame = 0; frame < 5; ++frame)
			{
				if (!player.Update(app.GetDisplay()))
					return 4;

				app.UpdateDisplay();
				std::this_thread::sleep_for(std::chrono::milliseconds(32));
			}

			player.Stop();

			if (player.IsPlaying())
				return 5;
		}
		// Replacing a running movie must release its decoder even when the new open fails.
		player.Start();

		if (!player.IsPlaying() || player.Open(nullptr, audio) || player.IsPlaying())
			return 7;

		player.Start();

		if (player.IsPlaying() || player.Update(app.GetDisplay()))
			return 8;

		player.Close();
		player.Close();
	}

	// Leave a live decoder for the player destructor.

	if (!player.Open(path, false))
		return 9;

	player.Start();

	return player.IsPlaying() ? 0 : 10;
}

int main(int argc, char** argv)
{
	NRemaster::gGameVariant = NRemaster::EGameVariant::Cultures2;
	NXSys2DApp::SApplicationControl control;
	NXSys2DApp::CApplication app(control);

	if (argc != 2 || !app.StartUp())
		return 1;

	const int result = Exercise(app, argv[1]);

	return NVideo::CVideoPlayer::sTheObjectPtr ? 11 : result;
}