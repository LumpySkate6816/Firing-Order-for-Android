#ifndef FIRING_ORDER_NO_APP
#define FIRING_ORDER_NO_APP
#endif

#include "firing-order.cpp"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#define LOG_TAG "FiringOrderNDK"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

    template <typename Spec>
    std::string extractSpecName(const Spec& spec, int index) {
        if constexpr (requires { spec.name; }) {
            return std::string(spec.name);
        } else if constexpr (requires { spec.title; }) {
            return std::string(spec.title);
        } else {
            return "Engine " + std::to_string(index + 1);
        }
    }

    template <typename Eng, typename Spec>
    std::unique_ptr<Eng> createEngine(const Spec& spec, int sampleRate) {
        if constexpr (requires { Eng(spec, sampleRate); }) {
            return std::make_unique<Eng>(spec, sampleRate);
        } else if constexpr (requires { Eng(spec); }) {
            return std::make_unique<Eng>(spec);
        } else if constexpr (requires { Eng(); }) {
            auto eng = std::make_unique<Eng>();
            if constexpr (requires { eng->init(spec); }) {
                eng->init(spec);
            } else if constexpr (requires { eng->load(spec); }) {
                eng->load(spec);
            }
            return eng;
        }
    }

    template <typename Stu, typename Eng>
    std::unique_ptr<Stu> createStudio(Eng& eng, int sampleRate) {
        if constexpr (requires { Stu(eng, sampleRate); }) {
            return std::make_unique<Stu>(eng, sampleRate);
        } else if constexpr (requires { Stu(sampleRate); }) {
            return std::make_unique<Stu>(sampleRate);
        } else if constexpr (requires { Stu(eng); }) {
            return std::make_unique<Stu>(eng);
        } else {
            return std::make_unique<Stu>();
        }
    }

    template <typename Eng>
    void callWarmStart(Eng& eng) {
        if constexpr (requires { eng.warmStart(); }) {
            eng.warmStart();
        } else if constexpr (requires { eng.warmStart(true); }) {
            eng.warmStart(true);
        } else if constexpr (requires { eng.warm_start(); }) {
            eng.warm_start();
        } else if constexpr (requires { eng.start(); }) {
            eng.start();
        }
    }

    template <typename Eng>
    void callHold(Eng& eng, float throttle, bool ignition) {
        if constexpr (requires { eng.hold(static_cast<double>(throttle), ignition); }) {
            eng.hold(static_cast<double>(throttle), ignition);
        } else if constexpr (requires { eng.hold(throttle); }) {
            if constexpr (requires { eng.ignition = ignition; }) {
                eng.ignition = ignition;
            }
            eng.hold(throttle);
        } else {
            if constexpr (requires { eng.throttle = throttle; }) {
                eng.throttle = throttle;
            }
            if constexpr (requires { eng.ignition = ignition; }) {
                eng.ignition = ignition;
            }
            if constexpr (requires { eng.setThrottle(throttle); }) {
                eng.setThrottle(throttle);
            }
            if constexpr (requires { eng.setIgnition(ignition); }) {
                eng.setIgnition(ignition);
            }
        }
    }

    template <typename Eng>
    float readEngineRpm(const Eng& eng) {
        if constexpr (requires { eng.rpm; }) {
            return static_cast<float>(eng.rpm);
        } else if constexpr (requires { eng.getRpm(); }) {
            return static_cast<float>(eng.getRpm());
        } else if constexpr (requires { eng.crankRpm; }) {
            return static_cast<float>(eng.crankRpm);
        } else if constexpr (requires { eng.omega; }) {
            return static_cast<float>(eng.omega * 60.0 / (2.0 * 3.14159265358979323846));
        } else {
            return 0.0f;
        }
    }

    template <typename Stu, typename Eng>
    int callRender(Stu& studio, Eng& eng, float* scratch, int32_t numFrames, int sampleRate) {
        std::fill_n(scratch, static_cast<size_t>(numFrames) * 2, 0.0f);

        if constexpr (requires { studio.render(eng, scratch, numFrames, sampleRate); }) {
            studio.render(eng, scratch, numFrames, sampleRate);
        } else if constexpr (requires { studio.render(eng, scratch, numFrames); }) {
            studio.render(eng, scratch, numFrames);
        } else if constexpr (requires { studio.render(scratch, numFrames, eng); }) {
            studio.render(scratch, numFrames, eng);
        } else if constexpr (requires { studio.render(scratch, numFrames); }) {
            studio.render(scratch, numFrames);
        } else if constexpr (requires { studio.render(eng); }) {
            for (int32_t i = 0; i < numFrames; ++i) {
                scratch[i] = static_cast<float>(studio.render(eng));
            }
            return 1;
        } else if constexpr (requires { eng.render(scratch, numFrames); }) {
            eng.render(scratch, numFrames);
        }

        for (int32_t i = numFrames; i < numFrames * 2; ++i) {
            if (scratch[i] != 0.0f) {
                return 2;
            }
        }
        return 1;
    }

    std::mutex gSimMutex;
    std::mutex gErrorMutex;
    std::string gLastError;

    std::vector<EngineSpec> gSpecs;
    std::unique_ptr<Engine> gEngine;
    std::unique_ptr<Studio> gStudio;
    std::vector<float> gScratch;

    AAudioStream* gStream = nullptr;

    std::atomic<bool> gRunning{false};
    std::atomic<bool> gIgnition{true};
    std::atomic<float> gThrottle{0.0f};
    std::atomic<float> gCurrentRpm{0.0f};
    std::atomic<int> gSampleRate{48000};
    std::atomic<int> gSelectedIndex{0};
    std::atomic<int> gChannelCount{2};

    void setLastError(const std::string& msg) {
        std::lock_guard<std::mutex> lock(gErrorMutex);
        gLastError = msg;
        if (!msg.empty()) {
            LOGE("%s", msg.c_str());
        }
    }

    void ensureSpecsLoaded() {
        if (gSpecs.empty()) {
            gSpecs = makeEngines();
        }
    }

    bool buildSimulationLocked(int index, int sampleRate) {
        ensureSpecsLoaded();
        if (gSpecs.empty()) {
            setLastError("No engines found in makeEngines().");
            return false;
        }

        int clamped = std::clamp(index, 0, static_cast<int>(gSpecs.size()) - 1);
        gSelectedIndex.store(clamped, std::memory_order_relaxed);

        gEngine = createEngine<Engine>(gSpecs[clamped], sampleRate);
        gStudio = createStudio<Studio>(*gEngine, sampleRate);

        if (gIgnition.load(std::memory_order_relaxed)) {
            callWarmStart(*gEngine);
        }

        gCurrentRpm.store(readEngineRpm(*gEngine), std::memory_order_relaxed);
        return true;
    }

    aaudio_data_callback_result_t audioDataCallback(
            AAudioStream* /*stream*/,
            void* /*userData*/,
            void* audioData,
            int32_t numFrames
    ) {
        auto* out = static_cast<float*>(audioData);
        const int channels = gChannelCount.load(std::memory_order_relaxed);

        if (!gRunning.load(std::memory_order_acquire)) {
            std::fill_n(out, static_cast<size_t>(numFrames) * channels, 0.0f);
            return AAUDIO_CALLBACK_RESULT_STOP;
        }

        std::unique_lock<std::mutex> lock(gSimMutex, std::try_to_lock);
        if (!lock.owns_lock() || !gEngine || !gStudio ||
            static_cast<int32_t>(gScratch.size()) < numFrames * 2) {
            std::fill_n(out, static_cast<size_t>(numFrames) * channels, 0.0f);
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }

        const float throttle = gThrottle.load(std::memory_order_relaxed);
        const bool ignition = gIgnition.load(std::memory_order_relaxed);
        const int sampleRate = gSampleRate.load(std::memory_order_relaxed);

        callHold(*gEngine, throttle, ignition);
        const int renderedChannels = callRender(*gStudio, *gEngine, gScratch.data(), numFrames, sampleRate);
        gCurrentRpm.store(readEngineRpm(*gEngine), std::memory_order_relaxed);

        if (channels == 2) {
            if (renderedChannels == 2) {
                for (int32_t i = 0; i < numFrames * 2; ++i) {
                    float s = gScratch[i];
                    if (!std::isfinite(s)) s = 0.0f;
                    out[i] = std::clamp(s, -1.0f, 1.0f);
                }
            } else {
                for (int32_t i = 0; i < numFrames; ++i) {
                    float s = gScratch[i];
                    if (!std::isfinite(s)) s = 0.0f;
                    s = std::clamp(s, -1.0f, 1.0f);
                    out[i * 2] = s;
                    out[i * 2 + 1] = s;
                }
            }
        } else {
            for (int32_t i = 0; i < numFrames; ++i) {
                float s = gScratch[i];
                if (!std::isfinite(s)) s = 0.0f;
                out[i] = std::clamp(s, -1.0f, 1.0f);
            }
        }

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
        gCurrentRpm.store(0.0f, std::memory_order_relaxed);
    }

} // namespace

extern "C" {

JNIEXPORT jobjectArray JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetEngineNames(JNIEnv* env, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gSimMutex);
    ensureSpecsLoaded();

    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray result = env->NewObjectArray(static_cast<jsize>(gSpecs.size()), stringClass, nullptr);

    for (jsize i = 0; i < static_cast<jsize>(gSpecs.size()); ++i) {
        std::string name = extractSpecName(gSpecs[i], i);
        jstring jName = env->NewStringUTF(name.c_str());
        env->SetObjectArrayElement(result, i, jName);
        env->DeleteLocalRef(jName);
    }

    return result;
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
    AAudioStreamBuilder_setSampleRate(builder, 48000);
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

    int32_t actualRate = AAudioStream_getSampleRate(stream);
    int32_t actualChannels = AAudioStream_getChannelCount(stream);
    int32_t bufferCapacity = AAudioStream_getBufferCapacityInFrames(stream);

    {
        std::lock_guard<std::mutex> lock(gSimMutex);
        gSampleRate.store(actualRate > 0 ? actualRate : 48000, std::memory_order_relaxed);
        gChannelCount.store(actualChannels > 0 ? actualChannels : 2, std::memory_order_relaxed);

        size_t scratchNeeded = static_cast<size_t>(std::max(8192, bufferCapacity * 4));
        if (gScratch.size() < scratchNeeded) {
            gScratch.assign(scratchNeeded, 0.0f);
        }

        if (!buildSimulationLocked(static_cast<int>(engineIndex), gSampleRate.load())) {
            AAudioStream_close(stream);
            return JNI_FALSE;
        }
    }

    gStream = stream;
    gRunning.store(true, std::memory_order_release);

    res = AAudioStream_requestStart(gStream);
    if (res != AAUDIO_OK) {
        setLastError(std::string("Failed to start AAudio stream: ") + AAudio_convertResultToText(res));
        closeStreamInternal();
        return JNI_FALSE;
    }

    LOGI("Audio started at %d Hz, %d channels, burst=%d", actualRate, actualChannels, burst);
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
std::lock_guard<std::mutex> lock(gSimMutex);
buildSimulationLocked(static_cast<int>(engineIndex), gSampleRate.load(std::memory_order_relaxed));
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetIgnition(
        JNIEnv* /*env*/,
jobject /*thiz*/,
jboolean on
) {
bool enabled = (on == JNI_TRUE);
bool wasEnabled = gIgnition.exchange(enabled, std::memory_order_relaxed);
if (enabled && !wasEnabled) {
std::lock_guard<std::mutex> lock(gSimMutex);
if (gEngine) {
callWarmStart(*gEngine);
}
}
}

JNIEXPORT void JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeSetThrottle(
        JNIEnv* /*env*/,
jobject /*thiz*/,
jfloat throttle
) {
float clamped = std::clamp(static_cast<float>(throttle), 0.0f, 1.0f);
gThrottle.store(clamped, std::memory_order_relaxed);
}

JNIEXPORT jfloat JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetRpm(JNIEnv* /*env*/, jobject /*thiz*/) {
    return gCurrentRpm.load(std::memory_order_relaxed);
}

JNIEXPORT jint JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetSampleRate(JNIEnv* /*env*/, jobject /*thiz*/) {
    return gSampleRate.load(std::memory_order_relaxed);
}

JNIEXPORT jboolean JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeIsRunning(JNIEnv* /*env*/, jobject /*thiz*/) {
    return gRunning.load(std::memory_order_acquire) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_lumpyskate_firing_1order_1android_NativeEngine_nativeGetLastError(JNIEnv* env, jobject /*thiz*/) {
    std::lock_guard<std::mutex> lock(gErrorMutex);
    return env->NewStringUTF(gLastError.c_str());
}

} // extern "C"