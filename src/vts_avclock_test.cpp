/**
 *  If not stated otherwise in this file or this component's LICENSE
 *  file the following copyright and licenses apply:
 *
 *  Copyright 2025 RDK Management
 *
 *  Licensed under the Apache License, Version 2.0 (the License);
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *  http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an AS IS BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <time.h>

#include "vts_avclock_test.h"

#define SAMPLE_PERIOD_MS 100          /* ms - how often the sampler reads the clock */
#define RATE_SETTLE_TIME_MS 300       /* ms - ignored after priming or resuming before measuring a playing rate */
#define MIN_RATE_WINDOW_MS 2000       /* ms - shortest window used to measure a playing rate */
#define MIN_PAUSE_WINDOW_MS 150       /* ms - shortest window used to check that a paused clock does not move */
#define POLL_PERIOD_MS 20             /* ms - how often a wait loop checks its condition */
#define DECODER_START_TIMEOUT_MS 30000 /* ms - longest wait for the video decoder to start before starting the sink */
#define PRIME_TIMEOUT_MS 30000        /* ms - longest wait for the clock to be primed (covers DECODER_START_TIMEOUT_MS) */
#define PCR_HOLD_MS 200               /* ms - longest PCR clock hold before the last PCR sample (two sample periods) */
#define EOS_TOLERANCE_MS 500          /* ms - the clock must reach each sink's end of stream PTS within this */
#define PAUSE_TOLERANCE_MS 20         /* ms - most a paused clock may move (one audio frame) */
#define MAX_STALL_MS 500              /* ms - longest time a playing clock may stay at the same value */
#define RATE_TOLERANCE 0.15           /* allowed difference between measured and expected rate */

/* Joins the thread when the scope ends, also on an exception: destroying a joinable std::thread terminates */
class ThreadJoiner
{
public:
    explicit ThreadJoiner(std::thread& thread) : mThread(thread) {}
    ~ThreadJoiner()
    {
        if (mThread.joinable())
        {
            mThread.join();
        }
    }

private:
    std::thread& mThread;
};

/*
 * Runs the four steps. cleanup() always runs, so a failed setup or test still releases the clock.
 * Exceptions are reported as test failures: in a concurrent run each session has its own thread, and an
 * exception escaping it would terminate the whole test process.
 */
void AVClockTest::execute()
{
    UT_LOG_INFO("[AVClock %d] %s (%s) starting", mClockId.value, mScenario.name.c_str(),
                mSecure ? "secure" : "non-secure");
    try
    {
        if (setup())
        {
            runTest();
            validate();
        }
    }
    catch (const std::exception& ex)
    {
        UT_LOG_ERROR("[AVClock %d] Exception in the session: %s", mClockId.value, ex.what());
        UT_ASSERT_TRUE(false);
    }
    catch (...)
    {
        UT_LOG_ERROR("[AVClock %d] Unknown exception in the session", mClockId.value);
        UT_ASSERT_TRUE(false);
    }

    try
    {
        cleanup();
    }
    catch (...)
    {
        UT_LOG_ERROR("[AVClock %d] Exception in cleanup", mClockId.value);
        UT_ASSERT_TRUE(false);
    }
}

/*
 * Opens the clock, sets the mode and rate (READY state only) and reads them back, starts the clock and
 * checks it is unprimed: no source runs yet, so getCurrentClockTime() must return null.
 */
bool AVClockTest::setup()
{
    /* Read the video stream first: a large stream takes seconds to read, which must not delay the
       video source once the clock is running */
    if (mScenario.useVideo)
    {
        bool isSinkAttached = true;
        mVideoDecodeTest = std::make_unique<videoDecoderTest>(mVideoPath.decoderId, mVideoPath.decoder,
                                                              mVideoPath.decoderControlListener,
                                                              mVideoPath.decoderEventListener, mAVBufferManager,
                                                              mSecure, mVideoPath.streamConfig, mAVbufferHelper,
                                                              isSinkAttached);
        if (!mVideoDecodeTest->prepareFrames())
        {
            UT_LOG_ERROR("[AVClock %d] Failed to read the video stream", mClockId.value);
            UT_ASSERT_TRUE(false);
            return false;
        }
    }

    AVCLOCK_OPEN_SUCCESS(mClock, mClockControlListener, mClockController, true);
    if (mClockController == nullptr)
    {
        UT_LOG_ERROR("[AVClock %d] open() returned no controller", mClockId.value);
        UT_ASSERT_TRUE(false);
        return false;
    }
    mClockOpened = true;

    AVCLOCK_SET_CLOCK_MODE_SUCCESS(mClock, mClockController, mScenario.clockMode, true);
    AVCLOCK_GET_CLOCK_MODE_SUCCESS(mClock, mClockController, mScenario.clockMode);

    if (mScenario.clockMode == avclock::ClockMode::PCR)
    {
        /* The playback rate cannot be used in PCR mode (IAVClockController.setPlaybackRate/getPlaybackRate) */
        AVCLOCK_SET_PLAYBACK_RATE_FAILURE_STATE_OR_MODE(mClock, mClockController, 1.0);
        AVCLOCK_GET_PLAYBACK_RATE_FAILURE_STATE_OR_MODE(mClock, mClockController);
    }
    else
    {
        AVCLOCK_SET_PLAYBACK_RATE_SUCCESS(mClock, mClockController, mScenario.playbackRate, true);
        AVCLOCK_GET_PLAYBACK_RATE_SUCCESS(mClock, mClockController, mScenario.playbackRate);
    }

    mClockControlListener->resetPrimedEvent();
    AVCLOCK_START_SUCCESS(mClock, mClockController, true);
    mClockStarted = true;

    std::optional<ClockTime> clockTime;
    AVCLOCK_GET_CURRENT_CLOCK_TIME_SUCCESS(mClock, mClockController, &clockTime);
    UT_ASSERT_FALSE(clockTime.has_value()) << "Clock is primed before any source was started";
    return true;
}

/*
 * Starts one thread per selected source and the sampler thread, waits for the sources to finish
 * and then stops the sampler.
 */
void AVClockTest::runTest()
{
    mStopSampler = false;
    mSamplerThread = std::thread(&AVClockTest::runSampler, this);
    if (mScenario.pauseAfterMs >= 0)
    {
        mRateThread = std::thread(&AVClockTest::runRateControl, this);
    }

    if (mScenario.useAudio)
    {
        mAudioThread = std::thread(&AVClockTest::runAudioPath, this);
    }
    if (mScenario.useVideo)
    {
        mVideoThread = std::thread(&AVClockTest::runVideoPath, this);
    }
    if (mScenario.usePcr)
    {
        mPcrThread = std::thread(&AVClockTest::runPcrFeeder, this);
    }

    for (std::thread* source : {&mAudioThread, &mVideoThread, &mPcrThread})
    {
        if (source->joinable())
        {
            source->join();
        }
    }
    mSourcesEndNs = getMonotonicRawNs();

    mStopSampler = true;
    for (std::thread* worker : {&mSamplerThread, &mRateThread})
    {
        if (worker->joinable())
        {
            worker->join();
        }
    }
}

/*
 * Checks the clock readings taken during the test:
 *  - onPrimed() came exactly once, with a valid ClockTime
 *  - once primed, the clock never returns to null and never goes backwards (also from the onPrimed() value)
 *  - the clock keeps moving until playback ends: it reaches each sink's end of stream PTS and never
 *    stays at the same value for long while playing
 *  - pause scenarios really paused and resumed
 *  - the clock runs at the expected rate in every rate segment (requested rate, 0.0 while paused,
 *    1.0 in PCR mode)
 */
void AVClockTest::validate()
{
    const size_t primedEventCount = mClockControlListener->getPrimedEventCount();
    UT_LOG_INFO("[AVClock %d] onPrimed received %zu time(s), %zu clock samples",
                mClockId.value, primedEventCount, mSamples.size());
    UT_ASSERT_EQUAL(primedEventCount, 1u) << "onPrimed must fire exactly once per started session";

    /* First primed sample */
    size_t firstPrimed = 0;
    while (firstPrimed < mSamples.size() && !mSamples[firstPrimed].primed)
    {
        firstPrimed++;
    }
    UT_ASSERT_TRUE(firstPrimed < mSamples.size()) << "Clock was never primed during the test";
    if (primedEventCount == 0 || firstPrimed >= mSamples.size())
    {
        return;
    }

    /* onPrimed() carries the first valid clock value: later readings start from it */
    const ClockTime primedClockTime = mClockControlListener->getPrimedClockTime();
    UT_ASSERT_TRUE(primedClockTime.clockTimeNs >= 0 && primedClockTime.sampleTimestampNs >= 0)
        << "Invalid onPrimed() ClockTime " << primedClockTime.clockTimeNs << " / " << primedClockTime.sampleTimestampNs;
    UT_ASSERT_TRUE(mSamples[firstPrimed].clockTimeNs >= primedClockTime.clockTimeNs)
        << "Clock " << mSamples[firstPrimed].clockTimeNs << " is before the onPrimed() value " << primedClockTime.clockTimeNs;

    /* Once primed: always primed and never going backwards. A clock driven by a source may hold its last
       value once the stream ends, while the paths tear down, so the rate is checked only up to the last
       sample where the clock still moved. */
    int64_t lastMoveNs = mSamples[firstPrimed].monotonicRawNs;  /* HAL time: end of the last rate window */
    int64_t lastMoveReadNs = mSamples[firstPrimed].readNs;     /* local time: compared with mSourcesEndNs (PCR) */
    int64_t lastClockNs = mSamples[firstPrimed].clockTimeNs;
    for (size_t i = firstPrimed + 1; i < mSamples.size(); i++)
    {
        UT_ASSERT_TRUE(mSamples[i].primed) << "Clock returned to unprimed after it was primed";
        if (mSamples[i].primed && mSamples[i - 1].primed)
        {
            UT_ASSERT_TRUE(mSamples[i].clockTimeNs >= mSamples[i - 1].clockTimeNs)
                << "Clock went backwards: " << mSamples[i - 1].clockTimeNs << " -> " << mSamples[i].clockTimeNs;
            if (mSamples[i].clockTimeNs > mSamples[i - 1].clockTimeNs)
            {
                lastMoveNs = mSamples[i].monotonicRawNs;
                lastMoveReadNs = mSamples[i].readNs;
                lastClockNs = mSamples[i].clockTimeNs;
            }
        }
    }

    /* The sinks present frames against this clock, so a clock that froze before playback ended never
       reaches the PTS reported by onEndOfStream() */
    const struct
    {
        bool used;
        int64_t eosPts;
        const char* name;
    } sinks[] = {{mScenario.useAudio, mAudioEosPts, "audio"}, {mScenario.useVideo, mVideoEosPts, "video"}};
    for (const auto& sink : sinks)
    {
        if (!sink.used)
        {
            continue;
        }
        UT_ASSERT_TRUE(sink.eosPts != IAVClock::UNDEFINED_TIME) << "No onEndOfStream() PTS from the " << sink.name << " sink";
        UT_ASSERT_TRUE(lastClockNs >= sink.eosPts - EOS_TOLERANCE_MS * 1000000LL)
            << "Clock stopped at " << lastClockNs << " ns, before the " << sink.name << " end of stream PTS "
            << sink.eosPts << " ns";
    }

    /* PCR has no end of stream: the feeder sends samples until it ends, so the clock must move until then */
    if (mScenario.usePcr)
    {
        UT_ASSERT_TRUE(mSourcesEndNs - lastMoveReadNs <= PCR_HOLD_MS * 1000000LL)
            << "Clock stopped moving " << (mSourcesEndNs - lastMoveReadNs) / 1000000 << " ms before the last PCR sample";
    }

    /* A pause scenario must pause and resume before the sources end, otherwise it tested nothing */
    if (mScenario.pauseAfterMs >= 0)
    {
        UT_ASSERT_EQUAL(mRateSegments.size(), 2u) << "Pause / resume did not happen before the sources ended";
    }

    /* Playback rate of each segment: from priming, then from each rate change made while primed */
    const int64_t primedNs = mSamples[firstPrimed].monotonicRawNs;
    std::vector<AVClockRateSegment> segments = {{primedNs, primedNs, expectedRate()}};
    segments.insert(segments.end(), mRateSegments.begin(), mRateSegments.end());
    for (size_t i = 0; i < segments.size(); i++)
    {
        const int64_t endNs = (i + 1 < segments.size()) ? segments[i + 1].requestNs : lastMoveNs;
        validateRate(segments[i], endNs);
    }
}

/*
 * Checks one rate segment: clock change / real time change between startNs and endNs. A playing rate
 * is measured after it settled; a pause is effective once setPlaybackRate(0.0) returns. A window too
 * short to measure fails the test: the rate check is the main check of every scenario.
 */
void AVClockTest::validateRate(const AVClockRateSegment& segment, int64_t endNs)
{
    const bool isPause = (segment.rate == 0.0);
    const int64_t windowStartNs = segment.startNs + (isPause ? 0 : RATE_SETTLE_TIME_MS * 1000000LL);
    const int64_t minWindowNs = (isPause ? MIN_PAUSE_WINDOW_MS : MIN_RATE_WINDOW_MS) * 1000000LL;
    size_t first = 0;
    while (first < mSamples.size() && mSamples[first].monotonicRawNs < windowStartNs)
    {
        first++;
    }
    size_t last = first;
    for (size_t i = first; i < mSamples.size() && mSamples[i].monotonicRawNs <= endNs; i++)
    {
        last = i;
    }
    if (first >= mSamples.size() || (mSamples[last].monotonicRawNs - mSamples[first].monotonicRawNs) < minWindowNs)
    {
        UT_LOG_ERROR("[AVClock %d] Window too short to check rate %.2f (stream too short?)", mClockId.value,
                     segment.rate);
        UT_ASSERT_TRUE(false) << "Clock rate " << segment.rate << " could not be measured";
        return;
    }
    const double realTimeNs = static_cast<double>(mSamples[last].monotonicRawNs - mSamples[first].monotonicRawNs);
    const double clockTimeNs = static_cast<double>(mSamples[last].clockTimeNs - mSamples[first].clockTimeNs);
    const double measuredRate = clockTimeNs / realTimeNs;
    UT_LOG_INFO("[AVClock %d] Measured rate %.3f over %.1f s (expected %.2f)", mClockId.value,
                measuredRate, realTimeNs / 1e9, segment.rate);
    if (isPause)
    {
        /* Rate 0.0 pauses the clock (IAVClockController.setPlaybackRate): it must not move */
        UT_ASSERT_TRUE(clockTimeNs <= PAUSE_TOLERANCE_MS * 1e6)
            << "Paused clock moved " << clockTimeNs / 1e6 << " ms in " << realTimeNs / 1e6 << " ms";
        return;
    }
    UT_ASSERT_TRUE(std::fabs(measuredRate - segment.rate) < RATE_TOLERANCE)
        << "Clock rate " << measuredRate << " does not match the expected rate " << segment.rate;

    /* A playing clock that freezes and later jumps forward can still show the right average rate (and reach
       the end of stream PTS): check that it never stays at the same value for long. Local read times are
       used, because a stale HAL reply repeats its sampleTimestampNs as well */
    int64_t lastMoveNs = mSamples[first].readNs;
    int64_t longestStallNs = 0;
    for (size_t i = first + 1; i <= last; i++)
    {
        if (mSamples[i].clockTimeNs > mSamples[i - 1].clockTimeNs)
        {
            lastMoveNs = mSamples[i].readNs;
        }
        else
        {
            longestStallNs = std::max(longestStallNs, mSamples[i].readNs - lastMoveNs);
        }
    }
    UT_ASSERT_TRUE(longestStallNs <= MAX_STALL_MS * 1000000LL)
        << "Clock did not move for " << longestStallNs / 1000000 << " ms while playing at rate " << segment.rate;
}

/*
 * Releases everything setup() created. Safe after a partial setup: only what was opened/started
 * is stopped/closed.
 */
void AVClockTest::cleanup()
{
    mStopSampler = true;
    for (std::thread* worker : {&mAudioThread, &mVideoThread, &mPcrThread, &mSamplerThread, &mRateThread})
    {
        if (worker->joinable())
        {
            worker->join();
        }
    }
    if (mClockStarted)
    {
        AVCLOCK_STOP_SUCCESS(mClock, mClockController, true);
        mClockStarted = false;
    }
    if (mClockOpened)
    {
        AVCLOCK_CLOSE_SUCCESS(mClock, mClockController, true);
        mClockOpened = false;
    }
    mClockController.clear();
    mVideoDecodeTest.reset();
}

/* In PCR mode the clock follows the PCR samples, which are sent at real time (rate 1.0) */
double AVClockTest::expectedRate() const
{
    return (mScenario.clockMode == avclock::ClockMode::PCR) ? 1.0 : mScenario.playbackRate;
}

/*
 * Audio path (same flow as the audio mixer test): the decoder test runs in its own thread and feeds
 * the sink test, which attaches the sink to this clock and plays the stream until it ends.
 */
void AVClockTest::runAudioPath()
{
    if (!waitToStart(mScenario.audioStartDelayMs))
    {
        return;
    }

    /* Failures are reported as test failures instead of escaping the worker thread */
    try
    {
        bool isSinkAttached = true;
        bool isClockInUse = true;       /* the session owns the clock; the sink only attaches to it */
        bool isMixerConnected = false;  /* no AudioMixer in the AV clock suite: no first-frame callbacks (0.23.0) */

        AudioDecoderTest decodeTest(mAudioPath.decoderId, mAudioPath.decoder, mAudioPath.decoderControlListener,
                                    mAudioPath.decoderEventListener, mAVBufferManager, mAVbufferHelper,
                                    mSecure, mAudioPath.streamConfig, isSinkAttached);
        std::thread decodeThread(&AudioDecoderTest::run, &decodeTest, false);
        ThreadJoiner decodeJoiner(decodeThread);

        AudioSinkTest sinkTest(mAudioPath.sinkId, mAudioPath.sink, mAudioPath.decoder,
                               mAudioPath.sinkControlListener, mAudioPath.sinkEventListener,
                               mAudioPath.decoderControlListener, mAVBufferManager, mAudioPath.decoderId,
                               mClockId, mSecure, mAudioPath.streamConfig, isClockInUse, isMixerConnected);
        sinkTest.run();

        /* The sink test reads only the controller listener's onEndOfStream(); the event listener keeps it.
           Read them all: the last one is this run's (an earlier failed run may have left one) */
        int64_t eosPts = IAVClock::UNDEFINED_TIME;
        while (mAudioPath.sinkEventListener->getNextEndOfStreamPTS(eosPts))
        {
            mAudioEosPts = eosPts;
        }

        /* Wait for the decoder to finish, then close its session (and pool) now that the pipeline is done */
        if (decodeThread.joinable())
        {
            decodeThread.join();
        }
        decodeTest.closeDecoderSession();
    }
    catch (const std::exception& ex)
    {
        UT_LOG_ERROR("Exception in runAudioPath: %s", ex.what());
        UT_ASSERT_TRUE(false);
    }
    catch (...)
    {
        UT_LOG_ERROR("Unknown exception in runAudioPath");
        UT_ASSERT_TRUE(false);
    }
}

/*
 * Video path: the decoder test runs in its own thread and feeds the sink test, which attaches the sink
 * to this clock and plays the stream until it ends. No video plane is mapped, so no first frame
 * rendered is expected (0.23.0).
 */
void AVClockTest::runVideoPath()
{
    if (!waitToStart(mScenario.videoStartDelayMs))
    {
        return;
    }

    /* Failures are reported as test failures instead of escaping the worker thread */
    try
    {
        bool isClockInUse = true;    /* the session owns the clock; the sink only attaches to it */
        bool isPlaneMapped = false;

        /* Clear decoder callbacks left from a previous session on the same decoder */
        mVideoPath.decoderControlListener->resetQueues();
        mVideoPath.decoderEventListener->resetQueues();

        /* Frames were read in setup() */
        videoDecoderTest& decodeTest = *mVideoDecodeTest;
        std::thread decodeThread(&videoDecoderTest::run, &decodeTest);
        ThreadJoiner decodeJoiner(decodeThread);

        /* Start the sink only once the decoder is STARTED: the sink test waits a limited time for the
           first frame, and decoder start-up can take longer (e.g. several decoders starting together) */
        const auto startDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(DECODER_START_TIMEOUT_MS);
        videodecoder::State decoderState = videodecoder::State::CLOSED;
        while (std::chrono::steady_clock::now() < startDeadline)
        {
            if (mVideoPath.decoder->getState(&decoderState).isOk() && decoderState == videodecoder::State::STARTED)
            {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(POLL_PERIOD_MS));
        }
        UT_LOG_INFO("[AVClock %d] Video decoder %d state %s before starting the sink", mClockId.value,
                    mVideoPath.decoderId.value, videodecoder::toString(decoderState).c_str());

        VideoSinkTest sinkTest(mVideoPath.sinkId, mVideoPath.sink, mVideoPath.decoder,
                               mVideoPath.sinkControlListener, mVideoPath.sinkEventListener,
                               mVideoPath.decoderControlListener, mAVBufferManager, mVideoPath.decoderId,
                               mClockId, mVideoPath.streamConfig, isClockInUse, isPlaneMapped);
        sinkTest.run();

        /* The sink test clears the EOS list when it starts; the last entry is the final onEndOfStream() */
        const std::vector<int64_t> eosPts = mVideoPath.sinkEventListener->getEosPTS();
        if (!eosPts.empty())
        {
            mVideoEosPts = eosPts.back();
        }

        /* Wait for the decoder to finish, then close its session before the test objects go out of scope */
        if (decodeThread.joinable())
        {
            decodeThread.join();
        }
        decodeTest.closeDecoderSession();
    }
    catch (const std::exception& ex)
    {
        UT_LOG_ERROR("Exception in runVideoPath: %s", ex.what());
        UT_ASSERT_TRUE(false);
    }
    catch (...)
    {
        UT_LOG_ERROR("Unknown exception in runVideoPath");
        UT_ASSERT_TRUE(false);
    }
}

/*
 * PCR feeder: sends each PCR sample at its real-time offset from the first one, with the
 * CLOCK_MONOTONIC_RAW time it was "received" (IAVClockController.notifyPCRSample).
 */
void AVClockTest::runPcrFeeder()
{
    if (mPcrValues.empty())
    {
        UT_LOG_ERROR("[AVClock %d] No PCR samples configured", mClockId.value);
        UT_ASSERT_TRUE(false);
        return;
    }
    const int64_t firstPcrNs = mPcrValues.front();
    const auto startTime = std::chrono::steady_clock::now();
    for (const int64_t pcrNs : mPcrValues)
    {
        std::this_thread::sleep_until(startTime + std::chrono::nanoseconds(pcrNs - firstPcrNs));
        const int64_t sampleTimestampNs = getMonotonicRawNs();
        AVCLOCK_NOTIFY_PCR_SAMPLE_SUCCESS(mClock, mClockController, pcrNs, sampleTimestampNs, true);
    }
}

/*
 * Rate control (pause scenarios, as in the IAVClockController rate sequence): pauseAfterMs after the
 * clock is primed the rate is set to 0.0, and pauseTimeMs later the requested rate is restored so the
 * sources can play to the end. Each change is recorded as a new rate segment for validate().
 */
void AVClockTest::runRateControl()
{
    if (!waitForPrimed())
    {
        return;
    }
    const auto primedTime = std::chrono::steady_clock::now();
    struct RateChange
    {
        int32_t afterPrimedMs;
        double rate;
    };
    const RateChange changes[] = {{mScenario.pauseAfterMs, 0.0},
                                  {mScenario.pauseAfterMs + mScenario.pauseTimeMs, mScenario.playbackRate}};
    for (const auto& change : changes)
    {
        const auto changeTime = primedTime + std::chrono::milliseconds(change.afterPrimedMs);
        while (!mStopSampler && std::chrono::steady_clock::now() < changeTime)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(POLL_PERIOD_MS));
        }
        if (mStopSampler)
        {
            return;
        }
        const int64_t requestNs = getMonotonicRawNs();
        AVCLOCK_SET_PLAYBACK_RATE_SUCCESS(mClock, mClockController, change.rate, true);
        std::lock_guard<std::mutex> lock(mSampleMutex);
        mRateSegments.push_back({requestNs, getMonotonicRawNs(), change.rate});
    }
}

/*
 * Sampler: reads the clock every SAMPLE_PERIOD_MS until stopped. getCurrentClockTime() is called
 * directly (not through the logging macro) to keep the log small; one summary is logged in validate().
 */
void AVClockTest::runSampler()
{
    while (!mStopSampler)
    {
        std::optional<ClockTime> clockTime;
        Status status = mClockController->getCurrentClockTime(&clockTime);
        if (status.isOk())
        {
            AVClockSample sample;
            sample.primed = clockTime.has_value();
            if (sample.primed)
            {
                /* Same field checks as AVCLOCK_GET_CURRENT_CLOCK_TIME_SUCCESS, without its per-call logging */
                UT_ASSERT_TRUE(clockTime->clockTimeNs >= 0) << "Negative clockTimeNs " << clockTime->clockTimeNs;
                UT_ASSERT_TRUE(clockTime->sampleTimestampNs >= 0)
                    << "Negative sampleTimestampNs " << clockTime->sampleTimestampNs;
            }
            /* Primed: clockTimeNs was sampled at sampleTimestampNs, so the Binder / scheduling delay is not
               part of the measured rate */
            sample.readNs = getMonotonicRawNs();
            sample.monotonicRawNs = sample.primed ? clockTime->sampleTimestampNs : sample.readNs;
            sample.clockTimeNs = sample.primed ? clockTime->clockTimeNs : IAVClock::UNDEFINED_TIME;
            UT_LOG_DEBUG("[AVClock %d] sample: primed=%d clockTimeNs=%lld", mClockId.value, sample.primed,
                         static_cast<long long>(sample.clockTimeNs));
            std::lock_guard<std::mutex> lock(mSampleMutex);
            mSamples.push_back(sample);
        }
        else
        {
            UT_LOG_ERROR("[AVClock %d] getCurrentClockTime failed in the sampler (exception %d)",
                         mClockId.value, status.exceptionCode());
            UT_ASSERT_TRUE(false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(SAMPLE_PERIOD_MS));
    }
}

/* Waits until onPrimed() was received; false on timeout or when the test is stopping */
bool AVClockTest::waitForPrimed()
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(PRIME_TIMEOUT_MS);
    while (!mStopSampler && mClockControlListener->getPrimedEventCount() == 0 &&
           std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(POLL_PERIOD_MS));
    }
    return mClockControlListener->getPrimedEventCount() > 0;
}

/*
 * Delayed source ("...Before..." scenarios): starts delayMs after the other source primed the clock, so
 * the scenario checks the priming order and not only the thread start order. Fails the test when the
 * clock is not primed in time.
 */
bool AVClockTest::waitToStart(int32_t delayMs)
{
    if (delayMs <= 0)
    {
        return true;
    }
    if (!waitForPrimed())
    {
        UT_LOG_ERROR("[AVClock %d] Leading source did not prime the clock within %d ms", mClockId.value,
                     PRIME_TIMEOUT_MS);
        UT_ASSERT_TRUE(false);
        return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
    return true;
}

int64_t AVClockTest::getMonotonicRawNs()
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC_RAW, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000000000LL + now.tv_nsec;
}
