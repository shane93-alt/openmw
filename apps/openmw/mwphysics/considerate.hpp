#ifndef OPENMW_MWPHYSICS_CONSIDERATE_H
#define OPENMW_MWPHYSICS_CONSIDERATE_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <shared_mutex>
#include <thread>

namespace MWPhysics
{
    /// @brief A shared mutex that knows who can wait.
    /// @par The game itself locks it like any other. Work that has no hurry, such as light finding its way through a
    /// room, asks patiently: it steps aside for as long as the game is busy with the world, and a little longer.
    class ConsiderateMutex
    {
    public:
        void lock()
        {
            mWanted.fetch_add(1, std::memory_order_relaxed);
            mMutex.lock();
        }

        void unlock()
        {
            leave();
            mMutex.unlock();
        }

        void lock_shared()
        {
            mWanted.fetch_add(1, std::memory_order_relaxed);
            mMutex.lock_shared();
        }

        void unlock_shared()
        {
            leave();
            mMutex.unlock_shared();
        }

        void lockSharedPatiently()
        {
            // Not forever, or the light would stand still in a crowd
            for (int tries = 0; tries < 12 && busy(); ++tries)
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            mMutex.lock_shared();
        }

        void unlockSharedPatiently() { mMutex.unlock_shared(); }

    private:
        static std::int64_t now()
        {
            return std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }

        void leave()
        {
            mLastUse.store(now(), std::memory_order_relaxed);
            mWanted.fetch_sub(1, std::memory_order_relaxed);
        }

        bool busy() const
        {
            return mWanted.load(std::memory_order_relaxed) > 0
                || now() - mLastUse.load(std::memory_order_relaxed) < 120;
        }

        std::shared_mutex mMutex;
        std::atomic<int> mWanted{ 0 };
        std::atomic<std::int64_t> mLastUse{ 0 };
    };
}

#endif
