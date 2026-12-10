// The development builds' test channel (TestChannel.h): the Deck's window actions and its status, as a VST3 interface
// on the component, for the fake host's scenarios. Compiled only with SPOOL_TEST_FEATURES.

#include "Processor.h"

#if SPOOL_TEST_FEATURES

// The VST3 SDK headers JUCE bundles, as JUCE's own VST3 client includes them (the probe's pattern).
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY
#define JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY 1
#include <juce_audio_processors_headless/format_types/juce_VST3Headers.h>
#undef JUCE_VST3HEADERS_INCLUDE_HEADERS_ONLY

#include "TestChannel.h"

#include <atomic>
#include <mutex>

namespace spool::deck
{
    namespace
    {
        using namespace Steinberg;

        class Channel final : public IDeckTestChannel
        {
        public:
            explicit Channel(Processor& p) : processor(&p) {}

            tresult PLUGIN_API queryInterface(const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual(targetIid, kDeckTestChannelIid) || FUnknownPrivate::iidEqual(targetIid, FUnknown_iid))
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

            tresult PLUGIN_API getStatus(DeckStatus* status) override
            {
                if (status == nullptr || status->size != sizeof(DeckStatus))
                    return kInvalidArgument;
                const std::lock_guard<std::mutex> lock(mutex);
                if (processor == nullptr)
                    return kResultFalse;
                *status = processor->status();
                return kResultOk;
            }

            tresult PLUGIN_API command(int32 id, double value) override
            {
                const std::lock_guard<std::mutex> lock(mutex);
                if (processor == nullptr)
                    return kResultFalse;
                switch (static_cast<TestCommand>(id))
                {
                case TestCommand::Return:
                    processor->requestReturn();
                    return kResultOk;
                case TestCommand::SetMode:
                    processor->setMode(value != 0.0 ? DeckMode::Tape : DeckMode::Thru);
                    return kResultOk;
                case TestCommand::Resume:
                    processor->resumeTape();
                    return kResultOk;
                case TestCommand::SetSpeedCents:
                    processor->setSpeedCents(value);
                    return kResultOk;
                case TestCommand::ClearNotes:
                    processor->clearNotes(static_cast<std::uint32_t>(value));
                    return kResultOk;
                }
                return kInvalidArgument;
            }

            tresult PLUGIN_API applySettings(const char* utf8Json) override
            {
                if (utf8Json == nullptr)
                    return kInvalidArgument;
                juce::var patch;
                if (juce::JSON::parse(juce::String::fromUTF8(utf8Json), patch).failed() || patch.getDynamicObject() == nullptr)
                    return kInvalidArgument;
                const std::lock_guard<std::mutex> lock(mutex);
                if (processor == nullptr)
                    return kResultFalse;
                return processor->applySettings(patch) ? kResultOk : kInvalidArgument;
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
            explicit Extensions(Processor& processor) : channel(new Channel(processor)) {}

            ~Extensions() override
            {
                channel->detach();
                channel->release();
            }

            int32_t queryIAudioProcessor(const TUID targetIid, void** obj) override
            {
                if (FUnknownPrivate::iidEqual(targetIid, kDeckTestChannelIid))
                {
                    // JUCE's QueryInterfaceResult does not add the reference the caller will release.
                    channel->addRef();
                    *obj = static_cast<IDeckTestChannel*>(channel);
                    return kResultOk;
                }
                *obj = nullptr;
                return kNoInterface;
            }

            void detach() noexcept
            {
                channel->detach();
            }

        private:
            Channel* channel;
        };
    }

    std::unique_ptr<juce::VST3ClientExtensions> makeTestChannelExtensions(Processor& processor)
    {
        return std::make_unique<Extensions>(processor);
    }

    void detachTestChannel(juce::VST3ClientExtensions& extensions) noexcept
    {
        if (auto* ours = dynamic_cast<Extensions*>(&extensions))
            ours->detach();
    }
}

#endif
