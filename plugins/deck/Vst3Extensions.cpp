// The Deck's VST3 extensions (Vst3Extensions.h): IAudioPresentationLatency for the export print's head (6.8.3 step 5,
// FL 26.2 M7), and the development builds' test channel beside it.

#include "Vst3Extensions.h"

#include "Processor.h"

// The VST3 SDK headers JUCE bundles, as JUCE's own VST3 client includes them (the probe's pattern).
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY
#define JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY 1
#include <juce_audio_processors_headless/format_types/juce_VST3Headers.h>
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY

#include <atomic>
#include <mutex>

namespace spool::deck
{
    namespace
    {
        using namespace Steinberg;

        class PresentationLatency final : public Vst::IAudioPresentationLatency
        {
        public:
            explicit PresentationLatency(Processor& p) : processor(&p) {}

            tresult PLUGIN_API queryInterface(const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual(targetIid, Vst::IAudioPresentationLatency_iid)
                    || FUnknownPrivate::iidEqual(targetIid, FUnknown_iid))
                {
                    addRef();
                    *obj = this;
                    return kResultOk;
                }
                *obj = nullptr;
                return kNoInterface;
            }

            uint32 PLUGIN_API addRef() override
            {
                return ++references;
            }

            uint32 PLUGIN_API release() override
            {
                const auto remaining = --references;
                if (remaining == 0)
                    delete this;
                return remaining;
            }

            tresult PLUGIN_API setAudioPresentationLatencySamples(Vst::BusDirection direction, int32 busIndex,
                                                                  uint32 latencyInSamples) override
            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (processor != nullptr)
                    processor->notePresentationLatency(direction == Vst::kInput, static_cast<int>(busIndex),
                                                       static_cast<std::int64_t>(latencyInSamples));
                return kResultOk;
            }

            void detach() noexcept
            {
                const std::lock_guard<std::mutex> lock(mutex);
                processor = nullptr;
            }

        private:
            std::mutex mutex;
            Processor* processor;
            std::atomic<uint32> references{1};
        };

        class Extensions final : public juce::VST3ClientExtensions
        {
        public:
            Extensions(Processor& processor, juce::VST3ClientExtensions* innerExtensions)
                : latency(new PresentationLatency(processor)), inner(innerExtensions)
            {
            }

            ~Extensions() override
            {
                latency->detach();
                latency->release();
            }

            int32_t queryIAudioProcessor(const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual(targetIid, Vst::IAudioPresentationLatency_iid))
                {
                    // JUCE's QueryInterfaceResult does not add the reference the caller will release.
                    latency->addRef();
                    *obj = static_cast<Vst::IAudioPresentationLatency*>(latency);
                    return kResultOk;
                }
                if (inner != nullptr)
                    return inner->queryIAudioProcessor(targetIid, obj);
                *obj = nullptr;
                return kNoInterface;
            }

            void detach() noexcept
            {
                latency->detach();
            }

        private:
            PresentationLatency* latency;
            juce::VST3ClientExtensions* inner;
        };
    }

    std::unique_ptr<juce::VST3ClientExtensions> makeVst3Extensions(Processor& processor, juce::VST3ClientExtensions* inner)
    {
        return std::make_unique<Extensions>(processor, inner);
    }

    void detachVst3Extensions(juce::VST3ClientExtensions& extensions) noexcept
    {
        if (auto* ours = dynamic_cast<Extensions*>(&extensions))
            ours->detach();
    }
}
