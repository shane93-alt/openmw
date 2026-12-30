#ifndef OPENMW_MWRENDER_FILMRECORDER_H
#define OPENMW_MWRENDER_FILMRECORDER_H

#include <filesystem>
#include <string>

namespace osgViewer
{
    class Viewer;
}

namespace MWRender
{
    /// Records every frame into a video file, while the world moves on by exactly one video frame at a time.
    /// However long a frame takes to draw, the film is smooth.
    class FilmRecorder
    {
    public:
        static FilmRecorder& instance();

        void setUp(osgViewer::Viewer* viewer, const std::filesystem::path& folder);

        /// Safe to call from anywhere: takes effect at the start of the next frame.
        void request(const std::string& name, int framesPerSecond);

        /// Called once per frame by the main loop. Returns the length of this frame, or 0 when not filming.
        double beginFrame();

    private:
        osgViewer::Viewer* mViewer = nullptr;
        std::filesystem::path mFolder;
    };
}

#endif
