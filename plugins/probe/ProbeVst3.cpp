#include "ProbeVst3.h"

#include "support/ProbeWriter.h"

#include <atomic>

// The VST3 SDK headers JUCE bundles, as JUCE's own VST3 client includes them.
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY
#define JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY 1
#include <juce_audio_processors_headless/format_types/juce_VST3Headers.h>
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY

namespace spool::probe
{
    namespace
    {
        using namespace Steinberg;

        bool onMessageThread() noexcept
        {
            return juce::MessageManager::existsAndIsCurrentThread();
        }

        class PresentationLatency final : public Vst::IAudioPresentationLatency
        {
        public:
            explicit PresentationLatency (std::weak_ptr<ProbeWriter> w) : writer (std::move (w)) {}

            tresult PLUGIN_API queryInterface (const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual (targetIid, Vst::IAudioPresentationLatency_iid)
                    || FUnknownPrivate::iidEqual (targetIid, FUnknown_iid))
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

            tresult PLUGIN_API setAudioPresentationLatencySamples (Vst::BusDirection direction, int32 busIndex,
                                                                    uint32 latencyInSamples) override
            {
                if (const auto log = writer.lock())
                {
                    auto e = makeEvent (EventType::presentationLatency, onMessageThread());
                    e.u.presentationLatency.direction = (std::int32_t) direction;
                    e.u.presentationLatency.bus = (std::int32_t) busIndex;
                    e.u.presentationLatency.samples = (std::uint32_t) latencyInSamples;
                    log->push (e);
                }

                return kResultOk;
            }

        private:
            std::weak_ptr<ProbeWriter> writer;
            std::atomic<uint32> references { 1 };
        };

        class Extensions final : public juce::VST3ClientExtensions
        {
        public:
            explicit Extensions (std::weak_ptr<ProbeWriter> w)
                : writer (w), presentationLatency (new PresentationLatency (std::move (w)))
            {
            }

            ~Extensions() override
            {
                presentationLatency->release();
            }

            int32_t queryIAudioProcessor (const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual (targetIid, Vst::IAudioPresentationLatency_iid))
                {
                    presentationLatency->addRef();
                    *obj = static_cast<Vst::IAudioPresentationLatency*> (presentationLatency);
                    return kResultOk;
                }

                *obj = nullptr;
                return kNoInterface;
            }

            void setIComponentHandler (FUnknown*) override
            {
                if (const auto log = writer.lock())
                    log->push (makeEvent (EventType::componentHandler, onMessageThread()));
            }

            void setIHostApplication (FUnknown* context) override
            {
                const auto log = writer.lock();

                if (log == nullptr)
                    return;

                log->push (makeEvent (EventType::hostApplication, onMessageThread()));

                // The name the host gives itself, on the thread that hands the context over (the
                // host's, during initialize: never the audio thread).
                if (context == nullptr)
                    return;

                Vst::IHostApplication* host = nullptr;

                if (context->queryInterface (Vst::IHostApplication_iid, reinterpret_cast<void**> (&host)) == kResultOk
                    && host != nullptr)
                {
                    Vst::String128 name {};

                    if (host->getName (name) == kResultOk)
                    {
                        name[std::size (name) - 1] = 0;
                        const auto text = juce::String (juce::CharPointer_UTF16 (reinterpret_cast<const juce::CharPointer_UTF16::CharType*> (name)));
                        std::string fields = "\"name\":";
                        ProbeWriter::appendJsonString (fields, text.toStdString());
                        log->pushText ("hostName", fields, onMessageThread());
                    }

                    host->release();
                }
            }

        private:
            std::weak_ptr<ProbeWriter> writer;
            PresentationLatency* presentationLatency;
        };
    }

    std::unique_ptr<juce::VST3ClientExtensions> makeVst3Extensions (std::weak_ptr<ProbeWriter> writer)
    {
        return std::make_unique<Extensions> (std::move (writer));
    }
}
