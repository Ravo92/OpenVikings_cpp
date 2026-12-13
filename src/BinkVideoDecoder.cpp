#include "BinkVideoDecoder.h"
#include "RemasterLog.h"
#include "X2DDisplay.h"
#include "platform/NativeFiles.h"
#ifdef _WIN32
#include "platform/VideoAudioWin32.h"
#else
#include "platform/VideoAudioSDL.h"
#endif
#include <chrono>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <deque>
#include <limits>
#include <new>
#include <string>
#include <vector>

#pragma warning(push)
#pragma warning(disable : 4244) // Narrowing in FFmpeg's own inline numeric helpers.
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#pragma warning(pop)

namespace NVideo
{
	struct CBinkVideoDecoder::SPlayback
	{
		struct SFrameDeleter
		{
			void operator()(AVFrame* frame) const
			{
				av_frame_free(&frame);
			}
		};

		using FramePtr = std::unique_ptr<AVFrame, SFrameDeleter>;

		struct SVideoFrame
		{
			FramePtr frame;
			double time;
		};

		AVFormatContext* format = nullptr;
		AVCodecContext* video = nullptr;
		AVCodecContext* audio = nullptr;
		AVPacket* packet = nullptr;
		AVFrame* frame = nullptr;
		SwsContext* scaler = nullptr;
		SwrContext* resampler = nullptr;
		CVideoAudio sink;
		std::deque<SVideoFrame> frames;
		std::vector<std::uint8_t> pixels;
		int videoIndex = -1, audioIndex = -1;
		int sampleRate = 0, channels = 0;
		int width = 0, height = 0;
		double frameDuration = 0, nextFrameTime = 0, videoEnd = 0;
		std::chrono::steady_clock::time_point lastTick{ };
		double clockTime = 0;
		bool playing = false, eof = false, started = false;
		static constexpr double DecodeAheadSeconds = 0.25;
		static constexpr std::size_t MaxQueuedFrames = 32;
		static constexpr std::size_t MaxQueuedVideoBytes = 64 * 1024 * 1024;

		~SPlayback()
		{
			swr_free(&resampler);
			sws_freeContext(scaler);
			av_frame_free(&frame);
			av_packet_free(&packet);
			avcodec_free_context(&audio);
			avcodec_free_context(&video);
			avformat_close_input(&format);
		}

		bool OpenCodec(int index, AVCodecContext*& context)
		{
			const auto* parameters = format->streams[index]->codecpar;
			const AVCodec* codec = avcodec_find_decoder(parameters->codec_id);

			if (codec == nullptr)
				return false;

			context = avcodec_alloc_context3(codec);

			return context != nullptr && avcodec_parameters_to_context(context, parameters) >= 0 && avcodec_open2(context, codec, nullptr) >= 0;
		}

		void OpenAudio()
		{
			// Bink's first audio track matches the previous default track selection.

			for (unsigned i = 0; i < format->nb_streams; ++i)
			{
				const auto id = format->streams[i]->codecpar->codec_id;

				if (id == AV_CODEC_ID_BINKAUDIO_DCT || id == AV_CODEC_ID_BINKAUDIO_RDFT)
				{
					audioIndex = static_cast<int>(i);
					break;
				}
			}

			if (audioIndex < 0 || !OpenCodec(audioIndex, audio))
				return;

			if (audio->sample_rate < 8000 || audio->sample_rate > 192000 || audio->ch_layout.nb_channels < 1 || audio->ch_layout.nb_channels > 8)
				return;

			sampleRate = audio->sample_rate;
			channels = (std::min)(audio->ch_layout.nb_channels, 2);
			AVChannelLayout output{ };
			av_channel_layout_default(&output, channels);
			const int result = swr_alloc_set_opts2(&resampler, &output, AV_SAMPLE_FMT_S16, sampleRate, &audio->ch_layout, audio->sample_fmt, sampleRate, 0, nullptr);
			av_channel_layout_uninit(&output);

			if (result < 0 || swr_init(resampler) < 0)
			{

				return;
			}

			sink.Open(sampleRate, channels);
		}

		bool Open(const char* fileName, bool enableAudio)
		{
			const auto utf8 = NXBasics::NativePath(fileName).u8string();

			if (utf8.empty())
				return false;

			const AVInputFormat* bink = av_find_input_format("bink");

			if (bink == nullptr || avformat_open_input(&format, utf8.c_str(), bink, nullptr) < 0 || avformat_find_stream_info(format, nullptr) < 0)
				return false;

			videoIndex = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);

			if (videoIndex < 0 || format->streams[videoIndex]->codecpar->codec_id != AV_CODEC_ID_BINKVIDEO || !OpenCodec(videoIndex, video))
				return false;

			width = video->width;
			height = video->height;

			if (width <= 0 || height <= 0 || !NXSys2DApp::CDisplay::IsSupportedMode(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 32))
				return false;

			const auto pixelBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;

			if (width > (std::numeric_limits<int>::max)() / 4 || pixelBytes > MaxQueuedVideoBytes)
				return false;

			pixels.resize(pixelBytes);
			const AVRational rate = av_guess_frame_rate(format, format->streams[videoIndex], nullptr);

			if (rate.num <= 0 || rate.den <= 0)
				return false;

			frameDuration = av_q2d(av_inv_q(rate));

			if (!std::isfinite(frameDuration) || frameDuration <= 0)
				return false;

			packet = av_packet_alloc();
			frame = av_frame_alloc();

			if (packet == nullptr || frame == nullptr)
				return false;

			if (enableAudio)
			{
				OpenAudio();

				if (!sink.Active())
				{
					audioIndex = -1;
					swr_free(&resampler);
					avcodec_free_context(&audio);
					NRemaster::Logging::ReportError("OpenVikings: Bink audio unavailable; playing silently.\n");
				}
			}

			return true;
		}

		bool QueueAudio(const AVFrame* decoded)
		{
			// Bound corrupt/interleaved inputs rather than growing PCM queues indefinitely.

			if (decoded->nb_samples <= 0 || decoded->sample_rate != sampleRate || av_channel_layout_compare(&decoded->ch_layout, &audio->ch_layout) != 0 || decoded->format != audio->sample_fmt)
				return false;

			const int capacity = swr_get_out_samples(resampler, decoded->nb_samples);

			if (capacity <= 0 || capacity > sampleRate * 2)
				return false;

			std::vector<std::uint8_t> samples(static_cast<std::size_t>(capacity) * channels * 2);
			std::uint8_t* output[] = { samples.data() };
			const std::uint8_t* input[8]{ };
			const int planes = av_sample_fmt_is_planar(audio->sample_fmt) ? audio->ch_layout.nb_channels : 1;

			for (int i = 0; i < planes; ++i)
			{
				input[i] = decoded->extended_data[i];
			}

			const int count = swr_convert(resampler, output, capacity, input, decoded->nb_samples);

			if (count < 0)
				return false;

			if (count == 0)
				return true;

			return sink.Queue(std::move(samples), count * channels * 2);
		}

		bool Receive(AVCodecContext* codec)
		{
			for (;;)
			{
				const int result = avcodec_receive_frame(codec, frame);

				if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
					return true;

				if (result < 0)
					return false;

				bool accepted = true;

				if (codec == video)
				{
					if (frame->width != width || frame->height != height || frames.size() >= MaxQueuedFrames || (frames.size() + 1) * pixels.size() > MaxQueuedVideoBytes)
					{
						accepted = false;
					}
					else
					{
						const AVStream* stream = format->streams[videoIndex];
						double time = nextFrameTime;

						if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
						{
							const auto origin = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
							time = (static_cast<double>(frame->best_effort_timestamp) - static_cast<double>(origin)) * av_q2d(stream->time_base);
						}

						if (!std::isfinite(time) || time < 0 || time + 0.001 < nextFrameTime - frameDuration)
						{
							accepted = false;
						}
						else
						{
							FramePtr copy(av_frame_clone(frame));

							if (!copy)
							{
								accepted = false;
							}
							else
							{
								frames.push_back({ std::move(copy), time });
								nextFrameTime = time + frameDuration;
								videoEnd = nextFrameTime;
							}
						}
					}
				}
				else
				{
					accepted = QueueAudio(frame);
				}

				av_frame_unref(frame);

				if (!accepted)
				{

					return false;
				}
			}
		}

		bool Submit(AVCodecContext* codec, const AVPacket* input)
		{
			int result = avcodec_send_packet(codec, input);

			if (result == AVERROR(EAGAIN))
			{
				if (!Receive(codec))
					return false;

				result = avcodec_send_packet(codec, input);
			}

			return (result >= 0 || result == AVERROR_EOF) && Receive(codec);
		}

		bool Pump(double time)
		{
			for (unsigned work = 0; work < 512 && !eof && (frames.empty() || frames.back().time < time + DecodeAheadSeconds); ++work)
			{
				if (frames.size() >= MaxQueuedFrames || (frames.size() + 1) * pixels.size() > MaxQueuedVideoBytes)
					break;

				const int result = av_read_frame(format, packet);

				if (result == AVERROR_EOF)
				{
					eof = true;
					return Submit(video, nullptr) && (!sink.Active() || Submit(audio, nullptr)) && sink.Finish();
				}

				if (result < 0)
					return false;

				bool decoded = true;

				if (packet->stream_index == videoIndex)
				{
					decoded = Submit(video, packet);
				}
				else if (packet->stream_index == audioIndex && sink.Active())
				{
					decoded = Submit(audio, packet);
				}

				av_packet_unref(packet);

				if (!decoded)
					return false;
			}

			return true;
		}

		bool Start()
		{
			playing = false;
			sink.Reset();
			frames.clear();

			if (started && av_seek_frame(format, videoIndex, 0, AVSEEK_FLAG_BACKWARD) < 0)
				return false;

			started = true;
			avcodec_flush_buffers(video);

			if (audio != nullptr)
				avcodec_flush_buffers(audio);

			if (resampler != nullptr)
			{
				swr_close(resampler);

				if (swr_init(resampler) < 0)
					return false;
			}

			eof = false;
			nextFrameTime = 0;
			videoEnd = 0;

			if (!sink.Pause())
				return false;

			if (!Pump(0) || frames.empty())
				return false;

			clockTime = 0;
			lastTick = std::chrono::steady_clock::now();

			if (!sink.Resume())
				return false;

			playing = true;

			return true;
		}

		void Stop()
		{
			playing = false;

			sink.Pause();
		}

		bool Update(NXSys2DApp::CDisplay* display)
		{
			if (!playing || display == nullptr)
				return false;

			const auto now = std::chrono::steady_clock::now();
			double time = clockTime + std::chrono::duration<double>(now - lastTick).count();
			time = sink.Position(time);
			time = (std::max)(clockTime, time);
			clockTime = time;
			lastTick = now;

			if (!Pump(time))
				return false;

			FramePtr selected;

			while (!frames.empty() && frames.front().time <= time)
			{
				selected = std::move(frames.front().frame);
				frames.pop_front();
			}

			if (selected)
			{
				scaler = sws_getCachedContext(scaler, width, height, static_cast<AVPixelFormat>(selected->format), width, height, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr);

				if (scaler == nullptr)
					return false;

				std::uint8_t* output[] = { pixels.data(), nullptr, nullptr, nullptr };
				int strides[] = { width * 4, 0, 0, 0 };

				if (sws_scale(scaler, selected->data, selected->linesize, 0, height, output, strides) != height)
					return false;

				if (!display->VideoFrameToScreen(pixels.data(), width * 4, width, height, 32, 0x00FF0000, 0x0000FF00, 0x000000FF))
					return false;
			}
			// Retain the final frame for its full interval and let queued audio finish.

			if (eof && frames.empty() && sink.Empty() && time >= videoEnd)
				Stop();

			return true;
		}
	};

	CBinkVideoDecoder::CBinkVideoDecoder() = default;
	CBinkVideoDecoder::~CBinkVideoDecoder() = default;

	bool CBinkVideoDecoder::Open(const char* fileName, bool enableAudio)
	{
		mPlayback.reset();

		if (fileName == nullptr)
			return false;

		try
		{
			auto playback = std::make_unique<SPlayback>();

			if (!playback->Open(fileName, enableAudio))
				return false;

			mPlayback = std::move(playback);
			return true;
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CBinkVideoDecoder::Start()
	{
		try
		{
			if (mPlayback && mPlayback->Start())
				return true;
		}
		catch (const std::bad_alloc&)
		{
		}

		Stop();

		return false;
	}

	void CBinkVideoDecoder::Stop()
	{
		if (mPlayback)
			mPlayback->Stop();
	}

	bool CBinkVideoDecoder::Update(NXSys2DApp::CDisplay* display)
	{
		try
		{
			if (mPlayback && mPlayback->Update(display))
				return true;
		}
		catch (const std::bad_alloc&)
		{
		}

		NRemaster::Logging::ReportError("OpenVikings: Bink playback stopped after a decode/output failure.\n");
		Stop();

		return false;
	}

	bool CBinkVideoDecoder::IsPlaying() const
	{

		return mPlayback && mPlayback->playing;
	}
}