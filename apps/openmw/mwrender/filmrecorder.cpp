#include "filmrecorder.hpp"

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244)
#endif

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <memory>
#include <mutex>
#include <stdexcept>

#include <osg/Image>
#include <osgViewer/Viewer>
#include <osgViewer/ViewerEventHandlers>

#include <components/debug/debuglog.hpp>
#include <components/files/conversion.hpp>

namespace MWRender
{
    namespace
    {
        class Film
        {
        public:
            Film(const std::filesystem::path& path, int framesPerSecond)
                : mPath(Files::pathToUnicodeString(path))
                , mFramesPerSecond(framesPerSecond)
            {
            }

            ~Film() { close(); }

            void add(const osg::Image& image)
            {
                const std::lock_guard lock(mMutex);
                if (mFailed || mClosed)
                    return;
                try
                {
                    if (mFormat == nullptr)
                        open(image.s(), image.t());
                    if (image.s() != mWidth || image.t() != mHeight)
                        return;

                    const AVPixelFormat from = image.getPixelFormat() == GL_RGBA ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
                    mScaler = sws_getCachedContext(mScaler, mWidth, mHeight, from, mCodec->width, mCodec->height,
                        mCodec->pix_fmt, SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
                    if (mScaler == nullptr || av_frame_make_writable(mFrame) < 0)
                        throw std::runtime_error("no frame to write to");

                    // pictures from the graphics card start at the bottom
                    const int row = static_cast<int>(image.getRowSizeInBytes());
                    const std::uint8_t* const planes[1] = { image.data(0, mHeight - 1) };
                    const int strides[1] = { -row };
                    sws_scale(mScaler, planes, strides, 0, mHeight, mFrame->data, mFrame->linesize);
                    mFrame->pts = mCount++;
                    mFrame->quality = mCodec->global_quality;
                    encode(mFrame);
                }
                catch (const std::exception& e)
                {
                    Log(Debug::Error) << "Film: " << e.what();
                    mFailed = true;
                }
            }

            void close()
            {
                const std::lock_guard lock(mMutex);
                mClosed = true;
                if (mFormat != nullptr)
                {
                    if (mStarted && !mFailed)
                    {
                        try
                        {
                            encode(nullptr);
                        }
                        catch (const std::exception& e)
                        {
                            Log(Debug::Error) << "Film: " << e.what();
                        }
                        av_write_trailer(mFormat);
                    }
                    if (mFormat->pb != nullptr)
                        avio_closep(&mFormat->pb);
                    avformat_free_context(mFormat);
                    mFormat = nullptr;
                    Log(Debug::Info) << "Film: " << mCount << " frames in " << mPath;
                }
                avcodec_free_context(&mCodec);
                av_frame_free(&mFrame);
                av_packet_free(&mPacket);
                sws_freeContext(mScaler);
                mScaler = nullptr;
            }

        private:
            void open(int width, int height)
            {
                mWidth = width;
                mHeight = height;
                if (avformat_alloc_output_context2(&mFormat, nullptr, "avi", mPath.c_str()) < 0 || mFormat == nullptr)
                    throw std::runtime_error("no file format");
                const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
                if (codec == nullptr)
                    throw std::runtime_error("no video format");
                AVStream* const stream = avformat_new_stream(mFormat, nullptr);
                mCodec = avcodec_alloc_context3(codec);
                mFrame = av_frame_alloc();
                mPacket = av_packet_alloc();
                if (stream == nullptr || mCodec == nullptr || mFrame == nullptr || mPacket == nullptr)
                    throw std::runtime_error("out of memory");
                mCodec->width = width & ~1;
                mCodec->height = height & ~1;
                mCodec->pix_fmt = AV_PIX_FMT_YUV420P;
                mCodec->time_base = AVRational{ 1, mFramesPerSecond };
                mCodec->framerate = AVRational{ mFramesPerSecond, 1 };
                mCodec->gop_size = 15;
                mCodec->max_b_frames = 0;
                mCodec->thread_count = 8;
                mCodec->flags |= AV_CODEC_FLAG_QSCALE;
                mCodec->global_quality = FF_QP2LAMBDA * 2;
                mCodec->qmin = 1;
                mCodec->qmax = 3;
                mCodec->bit_rate = 200000000;
                if (mFormat->oformat->flags & AVFMT_GLOBALHEADER)
                    mCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                if (avcodec_open2(mCodec, codec, nullptr) < 0)
                    throw std::runtime_error("the video format does not open");
                avcodec_parameters_from_context(stream->codecpar, mCodec);
                stream->time_base = mCodec->time_base;
                mFrame->format = mCodec->pix_fmt;
                mFrame->width = mCodec->width;
                mFrame->height = mCodec->height;
                if (av_frame_get_buffer(mFrame, 0) < 0)
                    throw std::runtime_error("out of memory");
                if (avio_open(&mFormat->pb, mPath.c_str(), AVIO_FLAG_WRITE) < 0)
                    throw std::runtime_error("cannot write " + mPath);
                if (avformat_write_header(mFormat, nullptr) < 0)
                    throw std::runtime_error("cannot start the file");
                mStarted = true;
            }

            void encode(const AVFrame* frame)
            {
                if (avcodec_send_frame(mCodec, frame) < 0)
                    throw std::runtime_error("a frame was refused");
                while (avcodec_receive_packet(mCodec, mPacket) >= 0)
                {
                    av_packet_rescale_ts(mPacket, mCodec->time_base, mFormat->streams[0]->time_base);
                    mPacket->stream_index = 0;
                    if (av_interleaved_write_frame(mFormat, mPacket) < 0)
                        throw std::runtime_error("the disk is full or the file is locked");
                }
            }

            std::mutex mMutex;
            std::string mPath;
            int mFramesPerSecond;
            int mWidth = 0;
            int mHeight = 0;
            std::int64_t mCount = 0;
            bool mStarted = false;
            bool mFailed = false;
            bool mClosed = false;
            AVFormatContext* mFormat = nullptr;
            AVCodecContext* mCodec = nullptr;
            AVFrame* mFrame = nullptr;
            AVPacket* mPacket = nullptr;
            SwsContext* mScaler = nullptr;
        };

        class FilmOperation : public osgViewer::ScreenCaptureHandler::CaptureOperation
        {
        public:
            explicit FilmOperation(std::shared_ptr<Film> film)
                : mFilm(std::move(film))
            {
            }

            void operator()(const osg::Image& image, const unsigned int /*context*/) override { mFilm->add(image); }

        private:
            std::shared_ptr<Film> mFilm;
        };

        class FilmHandler : public osgViewer::ScreenCaptureHandler
        {
        public:
            explicit FilmHandler(CaptureOperation* operation)
                : osgViewer::ScreenCaptureHandler(operation, -1)
            {
            }

            void finish(osgViewer::Viewer& viewer) { removeCallbackFromViewer(viewer); }
        };

        struct State
        {
            std::mutex mMutex;
            bool mRequested = false;
            std::string mName;
            int mFramesPerSecond = 30;

            int mRunning = 0;
            std::shared_ptr<Film> mFilm;
            osg::ref_ptr<FilmHandler> mHandler;
        };

        State& state()
        {
            static State sState;
            return sState;
        }
    }

    FilmRecorder& FilmRecorder::instance()
    {
        static FilmRecorder sInstance;
        return sInstance;
    }

    void FilmRecorder::setUp(osgViewer::Viewer* viewer, const std::filesystem::path& folder)
    {
        mViewer = viewer;
        mFolder = folder;
    }

    void FilmRecorder::request(const std::string& name, int framesPerSecond)
    {
        State& s = state();
        const std::lock_guard lock(s.mMutex);
        s.mName.clear();
        std::copy_if(name.begin(), name.end(), std::back_inserter(s.mName),
            [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
        s.mFramesPerSecond = std::clamp(framesPerSecond, 10, 120);
        s.mRequested = true;
    }

    double FilmRecorder::beginFrame()
    {
        State& s = state();
        const std::lock_guard lock(s.mMutex);
        if (s.mRequested && mViewer != nullptr)
        {
            s.mRequested = false;
            if (s.mHandler != nullptr)
            {
                s.mHandler->finish(*mViewer);
                s.mHandler = nullptr;
                s.mFilm->close();
                s.mFilm = nullptr;
                s.mRunning = 0;
            }
            if (!s.mName.empty())
            {
                std::error_code error;
                std::filesystem::create_directories(mFolder, error);
                s.mFilm = std::make_shared<Film>(mFolder / (s.mName + ".avi"), s.mFramesPerSecond);
                s.mHandler = new FilmHandler(new FilmOperation(s.mFilm));
                s.mHandler->captureNextFrame(*mViewer);
                s.mRunning = s.mFramesPerSecond;
            }
        }
        return s.mRunning > 0 ? 1.0 / s.mRunning : 0.0;
    }
}
