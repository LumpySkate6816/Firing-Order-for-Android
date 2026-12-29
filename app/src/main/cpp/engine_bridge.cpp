#ifndef FIRING_ORDER_NO_APP
#define FIRING_ORDER_NO_APP
#endif

#include "firing-order.cpp"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <jni.h>
#include <sys/resource.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define LOG_TAG "FiringOrderNDK"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

    void enableArmFlushToZero() {
#if defined(__aarch64__)
        uint64_t fpcr = 0;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
        fpcr |= (1ULL << 24); // FZ bit: flush denormals to zero
        __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__SSE2__)
        flushDenormals();
#endif
    }

    constexpr int kBlockFrames = 256;
    constexpr int kRingFrames = 8192;
    constexpr int kRingMask = kRingFrames - 1;
    constexpr int kTargetFillFrames = 1536; // ~32 ms buffer at 48 kHz

    alignas(64) float gRing[kRingFrames * 2]{};
    std::atomic<uint64_t> gWritePos{0};
    std::atomic<uint64_t> gReadPos{0};

    std::mutex gErrorMutex;
    std::string gLastError;

    std::vector<EngineSpec> gSpecs;
    std::once_flag gSpecsOnce;

// Shared command queue between UI thread and render thread (mirrors runInteractive())
    std::mutex gCmdMutex;
    std::unique_ptr<Engine> gIncomingEngine;
    int gCmdShift = 0;
    bool gCmdNeutral = false;
    bool gCmdIgnition = false;
    bool gCmdColdStart = false;
    bool gCmdAutoToggled = false;
    bool gTelemetryReady = false;
    Telemetry gShownTelemetry{};

    std::atomic<double> gGasCmd{0.0};
    std::atomic<double> gBrakeCmd{0.0};
    std::atomic<double> gClutchCmd{0.0};
    std::atomic<bool> gAutoDrive{false};
    std::atomic<bool> gAutoGearbox{false};
    std::atomic<bool> gTraction{true};
    std::atomic<bool> gStallMode{false};
    std::atomic<int> gMic{0};
    std::atomic<double> gVolume{0.85};
    std::atomic<double> gCpuLoad{0.0};
    std::atomic<bool> gTooFast{false};

    std::atomic<bool> gRunning{false};
    std::atomic<bool> gEnginePrimed{false};
    std::atomic<int> gLoadGeneration{0};

    AAudioStream* gStream = nullptr;
    std::thread gRenderThread;

    void setLastError(const std::string& msg) {
        std::lock_guard<std::mutex> lock(gErrorMutex);
        gLastError = msg;
        if (!msg.empty()) {
            LOGE("%s", msg.c_str());
        }
    }

    void ensureSpecsLoaded() {
        std::call_once(gSpecsOnce, []() {
            gSpecs = makeEngines();
        });
    }

    void renderThreadLoop(int initialEngineIndex) {
        enableArmFlushToZero();
        setpriority(PRIO_PROCESS, 0, -16);

        ensureSpecsLoaded();
        if (gSpecs.empty()) {
            setLastError("No engines found in makeEngines().");
            gRunning.store(false, std::memory_order_release);
            return;
        }

        int clamped = std::clamp(initialEngineIndex, 0, static_cast<int>(gSpecs.size()) - 1);
        auto running = std::make_unique<Engine>(gSpecs[clamped]);
        running->setCold(0.0);
        running->start();

        Studio studio;
        AutoDriver driver;
        double level = 0.0;
        double cpuAvg = 0.0;
        float blockBuf[kBlockFrames * 2]{};

        {
            std::lock_guard<std::mutex> lock(gCmdMutex);
            gShownTelemetry = running->telemetry();
            gTelemetryReady = true;
        }
        gEnginePrimed.store(true, std::memory_order_release);

        while (gRunning.load(std::memory_order_acquire)) {
            const uint64_t w = gWritePos.load(std::memory_order_relaxed);
            const uint64_t r = gReadPos.load(std::memory_order_acquire);
            const uint64_t buffered = (w >= r) ? (w - r) : 0;

            if (buffered + kBlockFrames > kTargetFillFrames) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }

            const auto t0 = std::chrono::steady_clock::now();

            std::unique_ptr<Engine> nextEngine;
            {
                std::lock_guard<std::mutex> lock(gCmdMutex);
                if (gIncomingEngine) {
                    nextEngine = std::move(gIncomingEngine);
                }
                if (gCmdNeutral) {
                    running->neutral();
                    gCmdNeutral = false;
                }
                if (gCmdShift != 0) {
                    if (running->userShift(gCmdShift) == Engine::Shift::TooFast) {
                        gTooFast.store(true, std::memory_order_relaxed);
                    }
                    gCmdShift = 0;
                }
                if (gCmdIgnition) {
                    running->toggleIgnition();
                    gCmdIgnition = false;
                }
                if (gCmdColdStart) {
                    running->coldStart();
                    gCmdColdStart = false;
                }
                if (gCmdAutoToggled) {
                    gCmdAutoToggled = false;
                    driver.reset();
                    if (!gAutoDrive.load(std::memory_order_relaxed)) {
                        running->neutral();
                    }
                }
            }

            studio.mic.store(gMic.load(std::memory_order_relaxed));
            studio.volume.store(gVolume.load(std::memory_order_relaxed));

            if (gAutoDrive.load(std::memory_order_relaxed)) {
                running->setStall(false);
                driver.drive(*running, static_cast<double>(kBlockFrames) / RATE);
            } else {
                running->setStall(gStallMode.load(std::memory_order_relaxed));
                running->setThrottle(gGasCmd.load(std::memory_order_relaxed));
                running->setBrake(gBrakeCmd.load(std::memory_order_relaxed));
                running->setClutch(gClutchCmd.load(std::memory_order_relaxed));
                running->setAutomatic(gAutoGearbox.load(std::memory_order_relaxed));
            }
            running->setTraction(gTraction.load(std::memory_order_relaxed));

            if (nextEngine != nullptr) {
                studio.render(*running, blockBuf, kBlockFrames, 1.0, 0.0);
                driver.reset();
                std::swap(running, nextEngine);
                level = 0.0;
                studio.forget();
                // nextEngine goes out of scope here on the render thread
            } else {
                const double to = std::min(1.0, level + 0.5);
                studio.render(*running, blockBuf, kBlockFrames, level, to);
                level = to;
            }

            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            cpuAvg = cpuAvg * 0.95 + 0.05 * elapsed / (static_cast<double>(kBlockFrames) / RATE);
            gCpuLoad.store(cpuAvg, std::memory_order_relaxed);

            {
                std::lock_guard<std::mutex> lock(gCmdMutex);
                gShownTelemetry = running->telemetry();
            }

            // Write stereo block to ring buffer
            for (int i = 0; i < kBlockFrames; ++i) {
                const size_t idx = static_cast<size_t>((w + i) & kRingMask) * 2;
                gRing[idx] = blockBuf[i * 2];
                gRing[idx + 1] = blockBuf[i * 2 + 1];
            }
            gWritePos.store(w + kBlockFrames, std::memory_order_release);
        }
    }

    aaudio_data_callback_result_t audioDataCallback(
            AAudioStream* /*stream*/,
            void* /*userData*/,
            void* audioData,
            int32_t numFrames
    ) {
        enableArmFlushToZero();
        auto* out = static_cast<float*>(audioData);

        if (!gRunning.load(std::memory_order_acquire)) {
            std::fill_n(out, static_cast<size_t>(numFrames) * 2, 0.0f);
            return AAUDIO_CALLBACK_RESULT_STOP;
        }

        const uint64_t r = gReadPos.load(std::memory_order_relaxed);
        const uint64_t w = gWritePos.load(std::memory_order_acquire);
        const int32_t available = (w >= r) ? static_cast<int32_t>(std::min<uint64_t>(w - r, numFrames)) : 0;

        for (int32_t i = 0; i < available; ++i) {
            const size_t idx = static_cast<size_t>((r + i) & kRingMask) * 2;
            out[i * 2] = gRing[idx];
            out[i * 2 + 1] = gRing[idx + 1];
        }
        if (available < numFrames) {
            std::fill_n(out + available * 2, static_cast<size_t>(numFrames - available) * 2, 0.0f);
        }

        gReadPos.store(r + available, std::memory_order_release);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    void audioErrorCallback(AAudioStream* /*stream*/, void* /*userData*/, aaudio_result_t error) {
        setLastError(std::string("Audio stream error: ") + AAudio_convertResultToText(error));
        gRunning.store(false, std::memory_order_release);
    }

    void closeStreamInternal() {
        gRunning.store(false, std::memory_order_release);
        if (gStream != nullptr) {
            AAudioStream_requestStop(gStream);
            AAudioStream_close(gStream);
            gStream = nullptr;
        }
        if (gRenderThread.joinable()) {
            gRenderThread.join();
        }
        gWritePos.store(0, std::memory_order_relaxed);
        gReadPos.store(0, std::memory_order_relaxed);
        gEnginePrimed.store(false, std::memory_order_relaxed);
        gCpuLoad.store(0.0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(gCmdMutex);
            gIncomingEngine.reset();
            gShownTelemetry = Telemetry{};
            gTelemetryReady = false;
        }
    }

} // namespace

extern "C" {

JNIEXPORT jint JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineCount(JNIEnv* /*env*/, jobject /*thiz*/) {
    ensureSpecsLoaded();
    return static_cast<jint>(gSpecs.size());
}

JNIEXPORT jstring JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineName(JNIEnv* env, jobject /*thiz*/, jint index) {
    ensureSpecsLoaded();
    int i = std::clamp(static_cast<int>(index), 0, static_cast<int>(gSpecs.size()) - 1);
    return env->NewStringUTF(gSpecs[i].name.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineBlurb(JNIEnv* env, jobject /*thiz*/, jint index) {
    ensureSpecsLoaded();
    int i = std::clamp(static_cast<int>(index), 0, static_cast<int>(gSpecs.size()) - 1);
    return env->NewStringUTF(gSpecs[i].blurb.c_str());
}

JNIEXPORT jdouble JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineRedline(JNIEnv* /*env*/, jobject /*thiz*/, jint index) {
    ensureSpecsLoaded();
    int i = std::clamp(static_cast<int>(index), 0, static_cast<int>(gSpecs.size()) - 1);
    return gSpecs[i].redline;
}

JNIEXPORT jint JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineMaxGears(JNIEnv* /*env*/, jobject /*thiz*/, jint index) {
    ensureSpecsLoaded();
    int i = std::clamp(static_cast<int>(index), 0, static_cast<int>(gSpecs.size()) - 1);
    return gSpecs[i].gears;
}

JNIEXPORT jboolean JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeIsPropeller(JNIEnv* /*env*/, jobject /*thiz*/, jint index) {
    ensureSpecsLoaded();
    int i = std::clamp(static_cast<int>(index), 0, static_cast<int>(gSpecs.size()) - 1);
    return gSpecs[i].propeller ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeStartAudio(
        JNIEnv* /*env*/,
        jobject /*thiz*/,
        jint engineIndex
) {
    closeStreamInternal();
    setLastError("");

    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t res = AAudio_createStreamBuilder(&builder);
    if (res != AAUDIO_OK || builder == nullptr) {
        setLastError(std::string("Failed to create AAudio builder: ") + AAudio_convertResultToText(res));
        return JNI_FALSE;
    }

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(builder, RATE); // 48000 Hz matches Studio::render
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setDataCallback(builder, audioDataCallback, nullptr);
    AAudioStreamBuilder_setErrorCallback(builder, audioErrorCallback, nullptr);

    AAudioStream* stream = nullptr;
    res = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);

    if (res != AAUDIO_OK || stream == nullptr) {
        setLastError(std::string("Failed to open AAudio stream: ") + AAudio_convertResultToText(res));
        return JNI_FALSE;
    }

    int32_t burst = AAudioStream_getFramesPerBurst(stream);
    if (burst > 0) {
        AAudioStream_setBufferSizeInFrames(stream, burst * 3);
    }

    gStream = stream;
    gWritePos.store(0, std::memory_order_relaxed);
    gReadPos.store(0, std::memory_order_relaxed);
    gEnginePrimed.store(false, std::memory_order_relaxed);
    gRunning.store(true, std::memory_order_release);

    gRenderThread = std::thread(renderThreadLoop, static_cast<int>(engineIndex));

    // Wait briefly so the initial engine calibrates & fills the buffer before playback starts
    for (int wait = 0; wait < 200 && gRunning.load(std::memory_order_acquire); ++wait) {
        if (gEnginePrimed.load(std::memory_order_acquire) &&
            gWritePos.load(std::memory_order_acquire) >= kBlockFrames * 3) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    res = AAudioStream_requestStart(gStream);
    if (res != AAUDIO_OK) {
        setLastError(std::string("Failed to start AAudio stream: ") + AAudio_convertResultToText(res));
        closeStreamInternal();
        return JNI_FALSE;
    }

    LOGI("AAudio started at %d Hz (burst=%d)", AAudioStream_getSampleRate(gStream), burst);
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeStopAudio(JNIEnv* /*env*/, jobject /*thiz*/) {
    closeStreamInternal();
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSelectEngine(
        JNIEnv* /*env*/,
        jobject /*thiz*/,
        jint engineIndex
) {
    ensureSpecsLoaded();
    if (gSpecs.empty() || !gRunning.load(std::memory_order_acquire)) return;

    int idx = std::clamp(static_cast<int>(engineIndex), 0, static_cast<int>(gSpecs.size()) - 1);
    int gen = gLoadGeneration.fetch_add(1, std::memory_order_relaxed) + 1;

    // Build & calibrate the new engine on a detached thread so audio never stutters during switch
    std::thread([idx, gen]() {
        enableArmFlushToZero();
        auto eng = std::make_unique<Engine>(gSpecs[idx]);
        eng->setCold(0.0);
        eng->start();
        if (gLoadGeneration.load(std::memory_order_relaxed) != gen ||
            !gRunning.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(gCmdMutex);
        gIncomingEngine = std::move(eng);
    }).detach();
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetGas(JNIEnv* /*env*/, jobject /*thiz*/, jfloat gas) {
    gGasCmd.store(clampd(gas, 0.0, 1.0), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetBrake(JNIEnv* /*env*/, jobject /*thiz*/, jfloat brake) {
    gBrakeCmd.store(clampd(brake, 0.0, 1.0), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetClutch(JNIEnv* /*env*/, jobject /*thiz*/, jfloat clutch) {
    gClutchCmd.store(clampd(clutch, 0.0, 1.0), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeShiftUp(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdShift = 1;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeShiftDown(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdShift = -1;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeShiftNeutral(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdNeutral = true;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeToggleIgnition(JNIEnv* /*env*/, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdIgnition = true;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeColdStart(JNIEnv* /*env*/, jobject /*thiz*/) {
    gAutoDrive.store(false, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdColdStart = true;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetAutoDrive(JNIEnv* /*env*/, jobject /*thiz*/, jboolean on) {
    gAutoDrive.store(on == JNI_TRUE, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(gCmdMutex);
    gCmdAutoToggled = true;
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetAutomaticGearbox(JNIEnv* /*env*/, jobject /*thiz*/, jboolean on) {
    gAutoGearbox.store(on == JNI_TRUE, std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetTractionControl(JNIEnv* /*env*/, jobject /*thiz*/, jboolean on) {
    gTraction.store(on == JNI_TRUE, std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetStallMode(JNIEnv* /*env*/, jobject /*thiz*/, jboolean on) {
    gStallMode.store(on == JNI_TRUE, std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetMic(JNIEnv* /*env*/, jobject /*thiz*/, jint mic) {
    gMic.store(std::clamp(static_cast<int>(mic), 0, 2), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetVolume(JNIEnv* /*env*/, jobject /*thiz*/, jfloat vol) {
    gVolume.store(clampd(vol, 0.0, 1.5), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativePollTelemetry(
        JNIEnv* env,
        jobject /*thiz*/,
        jdoubleArray outValues,
        jintArray outFlags
) {
    Telemetry t{};
    {
        std::lock_guard<std::mutex> lock(gCmdMutex);
        if (gTelemetryReady) {
            t = gShownTelemetry;
        }
    }

    double vals[12] = {
            t.rpm,
            t.kmh,
            t.kw,
            t.nm,
            t.throttle,
            t.pedal,
            t.brake,
            1.0 - t.clutch, // clutch pedal travel (0 = out, 1 = pushed down)
            t.boost,
            t.g,
            t.slip,
            gCpuLoad.load(std::memory_order_relaxed)
    };

    int flags[11] = {
            t.gear,
            t.running ? 1 : 0,
            t.starting ? 1 : 0,
            t.limiter ? 1 : 0,
            t.shifting ? 1 : 0,
            t.clutchSlip ? 1 : 0,
            t.traction ? 1 : 0,
            t.launch ? 1 : 0,
            t.automatic ? 1 : 0,
            gRunning.load(std::memory_order_acquire) ? 1 : 0,
            gTooFast.exchange(false, std::memory_order_relaxed) ? 1 : 0
    };

    env->SetDoubleArrayRegion(outValues, 0, 12, vals);
    env->SetIntArrayRegion(outFlags, 0, 11, flags);
}

JNIEXPORT jstring JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetLastError(JNIEnv* env, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gErrorMutex);
    return env->NewStringUTF(gLastError.c_str());
}

} // extern "C"